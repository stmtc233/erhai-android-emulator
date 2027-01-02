# 设计文档（Design）

> 本文严格区分**已从源码核实的底层约束**与**待在 M0/M1 验证的假设**。在四项核心前提（非破坏性 vCPU kick、32 个 edge-only doorbell 可行性、单一固定 GPA 启动官方 AVD、无动态 stage-2 映射的软件渲染路径）全部证实之前，不提前承诺“零内核改动”或最终代码行数。

## 1. 问题定义与硬约束

目标：在 `onepluspad-2pro-macos >= 1.2.0`（SM8750，macOS 27.3.1，EL1 XNU）上，为 **Android Studio 官方模拟器（AVD / `qemu-system-aarch64`）** 提供原生 ARM64 硬件加速。

### 1.1 底层驱动 `Sm8750Gunyah` 精确 ABI（已源码核实）

来源：`onepluspad-2pro-macos` 的 `drivers/soc/virt/{Sm8750GunyahClient.h,Sm8750Gunyah.cpp,GunyahMachine.h,GunyahMachine.cpp,GunyahRm.h,GunyahAbi.h}` 与 `userland/virt/gunyah/src/{lib.rs,tree.rs}`。

- **IOKit 服务名**：`"Sm8750Gunyah"`（一个连接 = 一台 VM；连接关闭或进程退出时驱动尝试停机与回收，若 RM reclaim 失败则物理页会被保留并记录内核日志）。
- **权限检查**：`IOUserClient::copyClientEntitlement(task, "com.apple.security.hypervisor") == kOSBooleanTrue`。具备无 root 部署条件；但**官方二进制的签名不会自动继承给重编译/重签名产物**，须在 M0 实测验证最小 entitlement 集合在 SIP 开启下可正常完成 `IOServiceOpen`–`Stop`。
- **External Methods（3 个，头文件注释中空调用开销约 1.5 µs，非完整操作延迟）**：

| Selector | 参数 | 精确行为 |
| --- | --- | --- |
| `kSm8750GunyahCreate` (0) | in: `bytes`, `host_va` | **仅完成**：按 `SM8750_GUNYAH_CHUNK` (2 MiB) 倍数分配物理页，并用 `VM_FLAGS_FIXED \| VM_FLAGS_OVERWRITE` **破坏性覆盖**调用方在 `host_va` 的现有映射。**此时尚未执行 `kMemShare`**。 |
| `kSm8750GunyahStart` (1) | in: `dtb_offset`, `dtb_bytes`; structure in: `image_buf`; out: `vcpus` | 拷贝 boot parcel（上限 `kMostImage = 64 MiB`），执行 `ram.flush()` / `image.flush()` / `ic ialluis`，然后 **`MEM_LEND(image)`、`MEM_SHARE(ram)`**、`VM_CONFIG_IMAGE`、`VM_INIT`、获取 vCPU/doorbell 资源、`VM_START`。返回 `vcpuCount`；首个 vCPU 从 `image` 第 0 字节执行。**此调用是整个内存布局的不可逆提交点**。 |
| `kSm8750GunyahStop` (2) | 无 | 将 `stopping = true`、`down = true`，唤醒全部 vCPU 返回 `kSm8750GunyahEventExit`，等待退出并调用 `takeDown()`。**这是一次性销毁，不是暂停（pause）**。 |

- **External Traps（2 个，头文件注释中空调用开销约 0.3 µs，非完整 MMIO 延迟）**：

| Index | 参数 | 精确行为 |
| --- | --- | --- |
| `kSm8750GunyahRun` (0) | `vcpu_idx`, `Sm8750GunyahEvent *` | 运行 vCPU 直至 `None` / `Read` / `Write` / `Exit`。内部无 deadline 等待使用 `THREAD_ABORTSAFE`（是否能可靠实现非破坏性 kick 必须在 M1B 实测）。 |
| `kSm8750GunyahRing` (1) | `label`, `0` | 按 RM DTB 中 doorbell 的 `label` 调用 `kBellSend` 触发边沿 SPI virq。找不到 label 时返回 `kIOReturnNotFound`。 |

- **硬上限与内存/地址约束**：
  - `kVcpus = 8`，`kBells = 32`（**注意**：`GunyahMachine.cpp::resources()` 在超过 32 个 `kBellTx` 时会**静默忽略**多余资源而不会在 `Start` 报错，因此用户态必须在启动前做硬性阻断校验）。
  - `SM8750_GUNYAH_RAM_LABEL = 0x52414d`（`"RAM"`）。
  - Boot parcel：`image` 向上对齐至 2 MiB + RM DTB 独占 2 MiB 槽位（供 RM 原地追加属性）。
  - 地址空间：MMIO 与 GICv3 位于 `< 1 GiB`；`0x40000000`（1 GiB）首页由 RM 保留；boot `image` 建议放 `0x40200000`；guest RAM 位于 `1..64 GiB`，放在 `0x80000000`（2 GiB 起，与 `libkrun` 补丁 `0003` 一致）。
  - 物理内存分配：`Memory::allocate()` 走 `mach_vm_wire_level_monitor` 与连续物理块分配（优先 2 MiB，退化至 64 KiB），不是普通按需匿名页；内存碎片和 8 GB 宿主压力必须在设计中纳入考量。
  - Doorbell 属性：`EDGE_RISING`（1）、`source-can-clear`、`peer-default`（现有驱动只暴露 `kBellSend`，不代表用户态拥有 level 语义或 clear API）。
  - **连接关闭不自动解除宿主 VA 映射**：`host_va` 在连接关闭后仍保持映射，必须显式按生命周期回收。

### 1.2 目标代码基线（已核实）

本机 SDK：`~/Library/Android/sdk/emulator/source.properties`：
- `Pkg.Revision=37.3.10`
- `Pkg.BuildId=16970787`（**锁定精确 BuildId**，而非泛指 `emu-37-x-release`）

本机 `qemu-system-aarch64` 二进制：
- 基于 **QEMU 2.12** 分支（含 `virt-2.12-machine`、`hw/arm/ranchu.c`），并非上游 QEMU 9.x。
- 导入 23 个 `hv_*` 符号，**0 个 `hv_gic_*` 符号**（HVF 下在用户态模拟 GIC）。
- 本机 `lib/advancedFeatures.ini` 包含多项与内存/图形/启动强相关的特性（如 `FastSnapshotV1`、`QuickbootFileBacked`、`DynamicPartition`、`VirtioVsockPipe`、`VirtioGpuNext`、`GLDMA`、`GLDMA2`、`HostComposition`、`HasSharedSlotsHostMemoryAllocator`、`Minigbm`、`GuestAngle` 等），具体协商结果需在 M0 对齐目标源码与 AVD 镜像核实。

### 1.3 M0 源码取证结果（2027-01-01）

源码基线是 `external/qemu` 提交 `112a5c5e7954e4d34831d853476da67f35bc2967`。对应关系来自提交 `538bcdea` 的说明“Snap for 16970787 from 112a5c5e…”。官方二进制内嵌的 `v2.12.0-19097-g85fa07f04ef` 是 2020-12 的旧版本串，**不能用来定位源码**。

**源码核实：**

1. **主板是 `hw/arm/virt.c`**，不是 `ranchu.c`。本文其余各处的“Ranchu board”应按 `virt` 理解。
2. 主 RAM 位于 `VIRT_MEM = 0x40000000`，由 `memory_region_allocate_system_memory()` 分配。挪到 `0x80000000` 需要改 `a15memmap`，`loader_start` 会随之变化。
3. PCI 低窗口为 `0x10000000–0x3eff0000`，ECAM 为 `0x3f000000`，PCI 高窗口为 `32–64 GiB`。从 `0x80000000` 开始的单块 RAM 与它们不重叠。
4. macOS 上 `QuickbootFileBacked` 默认被关闭（`main.cpp` 的 `__APPLE__` 分支），但用户可以显式覆盖，所以仍需启动前检查。
5. 默认 GIC 是 GICv2 + v2m，必须改为与 Gunyah 一致的 GICv3 描述。
6. 动态 GPA 映射最终都汇入 `qemu_user_backed_ram_map/unmap`，上层入口有两个：`address_space_device` 的 `mapUserBackedRam`，以及 `virtio-gpu-3d.c` 的 `virtio_gpu_map_slot`（`RESOURCE_MAP`）。目标 GPA 都在 PCI 高窗口，不在主 RAM 内，当前 Gunyah ABI 无法满足。

**平板上核实（只读）：**

1. 驱动的 `Run` 被信号打断后，代码会返回 `None` 并保留 `resume`，不销毁 VM。实测见 1.4。
2. `Run` 没有类似 KVM `immediate_exit` 的参数，因此存在信号丢失窗口。实测与解决办法见 1.4。
3. 官方 AVD 在 `hv_vm_create` 处因 `SIGSYS` 崩溃，而 `emulator -accel-check` 仍返回可用，所以不能用它判断加速是否可用。
4. 目标镜像为 API 37.0 `google_apis_playstore/arm64-v8a` r7，`kernel-ranchu` 是 gzip 压缩的 ARM64 Image（Linux 6.12.81，4 KiB 页）。`virtio_mmio`、`virtio_blk`、`virtio_console` 是 ramdisk 内的模块。
5. AVD 配置为 2048 MB，模拟器实际提升到 4096 MB，RAM 会越过 4 GiB 边界。

### 1.4 M0 / M1A / M1B 平板实测结果（2027-01-01）

原始日志与测试程序见 [`docs/evidence/`](evidence/README.md) 和 [`tests/gunyah/`](../tests/gunyah/README.md)。共创建 93 台 64 MiB 的 VM，没有 panic 或内存回收失败。

**已验证：**

1. **权限**：ad-hoc 签名、只带 `com.apple.security.hypervisor` 的程序，在普通用户、SIP 开启时可以完成打开到 `Stop` 的全过程；去掉 entitlement 后打开驱动即被拒绝。
2. **入口状态**：EL1，MMU 与缓存关闭，中断屏蔽；`CNTFRQ_EL0 = 19.2 MHz`。1/2/4/8 字节 MMIO 正确，共享 RAM 可执行。
3. **vCPU 序号**与 `MPIDR_EL1` 低 8 位一致（8 个 vCPU 全部核对）。
4. **非破坏性 kick 不需要改驱动**。单次信号在 WFI 和满载下各 5000 次均返回，最长约 222 µs。
5. **普通写法会丢信号**：信号落在“检查标志”和“进入 `Run`”之间时，200 次全部卡住；随机时机下约 20 万次丢 1 次。
6. **解决办法**：把检查标志与 `svc` 放进同一小段汇编（`tests/gunyah/src/guest.s` 的 `enter`），信号处理函数发现线程停在这一段时把 PC 移到出口。正常窗口 20 万次、放大窗口 5 万次均未丢失，后者有 689 次由该机制救回。**QEMU 后端必须采用这种入口**。
7. **pause_all / resume_all**：2/4/8 vCPU，WFI、满载、混合负载，每组 1000 次全部通过，最慢 1.9 ms，寄存器与计数器无错误。

**对实现的约束：**

- PSCI 为 1.1，`smc` 与 `hvc` 均可用。
- guest 用带地址回写的指令访问 GIC 时，vCPU 以状态 7 失败（由改掉指令后不再出现推断）。真实内核是否会触发，M1C 检查。
- kick 延迟常见约 200 µs，与驱动阻塞前最多忙等 200 µs 的源码吻合。

**Doorbell 与退出码（M1B）：**

- 单个 doorbell 连续触发 100 万次，允许合并，最后一次从未丢失；mask/unmask、ISR 期间再触发、与 ACK 并发、改变 affinity 时均未丢失。
- 32 个 doorbell 可同时使用。第 33 个被驱动静默忽略，`Start` 仍成功，ring 时才返回 `0xe00002f0`，所以启动前的预检是必需的。
- 共享 level 线必须按 [DEVICE-MATRIX](DEVICE-MATRIX.md) 的规则补发，否则会卡住。
- `SYSTEM_OFF` 返回 `Off`，`SYSTEM_RESET` / `RESET2` 返回 `Reset`。
- 带回写的 MMIO 读会让该 vCPU 的 `Run` 返回 `0xe00002c7`，其他 vCPU 继续睡眠，用户态必须主动调用 `Stop`。

**M1C：启动官方 `kernel-ranchu`**（[`m1c-linux.log`](evidence/m1c-linux.log)、[`m1c-repeat.log`](evidence/m1c-repeat.log)）

- 未修改的目标镜像内核以 `0x80000000` 为 RAM 起点启动到 `/init`，1/2/4/8 vCPU 全部 online，timer 正常。
- 512 MiB 下，每种 vCPU 数的关机和重启各 10 次，全部正常。1 GiB 和 2 GiB 只验证了少数几次。
- 在 `0x0a003c00` 放置 virtio-mmio 磁盘，用镜像自带模块读取 16 MiB，哈希全部一致。
- 真实内核没有触发状态 7。

**M1C 带来的约束：**

- **Guest DTB 中所有经 doorbell 投递的 SPI 必须声明为边沿触发。** 声明为 level 时，二十几次磁盘请求引起 100001 次中断，内核随后关闭该中断；声明为 edge 时为 14 次。`virt` 板默认把 PL011、PCI INTx 和 goldfish 设备声明为 level，后端必须改写。
- **RAM 分配取决于物理内存碎片，不是固定上限。** 驱动以 2 MiB 起、最小 64 KiB 的连续物理块分配，任一块找不到就整体失败（[`m1c-memory.log`](evidence/m1c-memory.log)）。
  - 重启前，在大量创建 VM 且日常程序运行的状态下，1–4 GiB 连续 104 次失败。等待重试、先占用再释放内存均无效。
  - 重启后 8 分钟内 23 次全部成功：2 GiB 15 次、2.5 GiB 5 次、4 GiB 3 次。
  - 之后每 10 分钟测一次 2 GiB，到重启后 69 分钟为止 6/6 成功，累计 29/29。2 GiB 所需的块数从 793 最高升到约 22000，最后回落到约 16000，没有持续变差。期间另跑了约 50 台测试 VM，也没有引起失败。
  - 这段时间平板负载较轻，空闲内存约 3 GiB。重启前连续失败的原因仍未查明，重度使用下的情况待验证。
  - 4 GiB 分配时空闲内存最低只剩 123 MiB，MVP 以 2 GiB 为目标。
  - 开机约 4 小时 20 分、创建过约 180 台 VM 后再次失败：1 GiB 起每次失败，512 MiB 成功，空闲约 2.8 GiB，重启恢复。
  - 源码：64 KiB 下限是为了少占 RM 的固定堆（`GunyahMachine.cpp` 的 `Memory::allocate()`）；失败码 3 是 `KERN_NO_SPACE`，不是固定内存上限。XNU 的 `cpm_allocate()` 本可搬动普通页面，为什么仍凑不出 64 KiB 尚未查明。上游 1.3.0 没有改这部分驱动。
  - 频繁启动时：重启后第 78 分钟失败一次，重试即恢复；第 1 小时 45 分、启动过 21 次安卓后，2 GiB 连续 16 次被拒。
  - 日常频率下（约每半小时一轮，每轮用 10 分钟，[`m3-daily.log`](evidence/m3-daily.log)）：最快在开机 36 分钟、只完整启动过 2 次安卓后失败，当时空闲约 2.6 GiB，没开 Android Studio。之后 5 个多小时里，2 GiB 申请 15 轮成功 5 轮，不重启也会自行恢复，又再次失败。2 GiB 失败后改用 `-memory 1536`，9 次成功 4 次。
  - 空闲内存多少不能预测成败：成功时 2.5–3.3 GiB，失败时 2.0–3.2 GiB。写满再释放 2.3 GiB 也没有用。wired 内存没有持续上涨，不像泄漏。10 次失败中有 9 次 `mediaanalysisd` 在内存占用前五，5 次成功前它都不在；这只是同时出现，因果未证实。
  - 后端在失败后等 1、2、4 秒各重试一次，只救回过一次。
  - 上游 [issue #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339) 已确认：64 KiB 内只要有一页 wired，整块就不能用。维护者选择在驱动里改用 32、16 KiB 小块，并让内核在失败时先回收再找，不接受驱动长期预留。内核的搜索记录（`num=16, … dumped run`）只在 `sudo dmesg` 里，`log stream` 看不到，尚未取得。
  - 由另一个进程提前占好内存再交给模拟器，已实测不可行（[`m3-reserve.log`](evidence/m3-reserve.log)）：内存可以共享，但 macOS 不允许把 IOKit 连接端口交给别的进程。
  - 当前结论：这是日常使用的主要障碍，本仓库内没有可靠的解决办法，等待上游改驱动。
- launcher 按 API 级别强制最低 RAM（`main-common.c:1260` 起）：**API 37 为 4096 MB**，API 34–36 为 2560 MB，API 29–33 为 2048 MB。`-lowram` 可以取消下限。MVP 需要据此选择镜像或参数。

**M2A 驱动层带来的约束（平板实测）：**

- **1 GiB 是 MMIO 的硬边界。** 客户机访问 `0x40000000` 以下的地址会正常退出到用户态；访问以上没有映射的地址（含 4 GiB、32 GiB）会在客户机内触发外部中止（ESR `0x96000010`），宿主收不到任何退出。IPA 是 36 位，不是位宽问题。
  - PCI 高窗口（32–64 GiB）因此不能用，后端关闭它，BAR 全部放进 `0x10000000–0x3eff0000`。
  - `goldfish_address_space` 在 Apple arm64 上有 8 GiB 的 BAR，放不进低窗口，宿主内存也无法动态映射，所以 Gunyah 下不创建这个设备。依赖它的客户机功能（goldfish 视频解码、Vulkan 和部分 gralloc 路径）会缺失。实测 API 37 没有它也能完整启动。
  - `virtio-gpu-pci` 有 4 GiB 的宿主内存窗口（BAR 4），同样放不下。平板实测时内核报告 `BAR 4 … no space`，随后停在 `virtio_pci.ko`。源码原因：`virt.c` 允许 BAR 位于地址 0（`pci_allow_0_address`），没有分到地址的 BAR 会映射到 0，盖住其他 BAR。Gunyah 下不创建这个 BAR 和对应的共享内存能力；客户机不能使用 host visible blob。修改后的正式包（`55e5402`）能完整启动 API 37。
- **`Minigbm` 与 `RefCountPipe` 同时开启会泄漏画面。** `RefCountPipe` 默认开启。平板上连续切换应用 1 分钟，原设置结束时占 3661 MB，只关 `RefCountPipe` 为 2575 MB（各测一次，含约 2 GiB 客户机 RAM）；换成官方的 gfxstream 库同样上涨。QEMU 已把资源释放命令全部转给渲染库。
  - 源码（gfxstream `501867e6`，按发布时间推定为 37.3.10 所用提交）：`VirtioGpuResource::Destroy()`（`host/virtio_gpu_resource.cpp:307`）调用 `closeColorBuffer()`，而它在 `RefCountPipe` 开启时直接返回（`host/frame_buffer.cpp:2296`），只等 goldfish gralloc 的通知；minigbm 不发这个通知（推断）。
  - 不是 Gunyah 后端独有：Mac mini 上未修改的官方模拟器加 HVF，用同样的 Minigbm 参数约 3.5 分钟从 4.1 GB 涨到 6.3 GB；只加 `-RefCountPipe` 后，打开 50 次应用内存在 5.2–5.4 GB 之间波动，约 10 MB 的缓冲停在 51–59 块。默认图形参数下停在 25–30 块（每种参数样本很少，只看趋势）。
- **GLES 3.1 硬件渲染只能走 ANGLE + KosmicKrisp。** 见 4.3。
- GICD `0x08000000`、GICR `0x080A0000` 与 QEMU 原有地址一致，可以直接使用。用 C 库启动官方内核，1/4/8 vCPU 各 5 次关机和重启，30 次全部通过，含不连续的 doorbell 编号和位于 INTID 33 的 PL011。
- 镜像的 `virtio_pci.ko` 在 MSI-X 失败后回退到共享 INTx（反汇编结论；平板上 API 37 的 4 条 INTx 计数正常，没有中断风暴）。

**尚未覆盖**：重度或长时间日常使用后的内存分配成功率；`None` 返回时仍有未取走的 MMIO 读结果（约 6250 万次应答中未出现，源码显示会保留该值）；系统睡眠唤醒；真实 QEMU 线程模型。

## 2. 方案选型对比

| 方案 | 官方 AVD 兼容潜力 | 工程复杂度 | 结论 |
| --- | --- | --- | --- |
| 纯 `Hypervisor.framework` 垫片 | 很低 | 极高 | 放弃（EL2 固件不支持所需的寄存器读写与 GIC 截获） |
| 强行在现有 HVF backend 内塞 Gunyah | 低 | 高 | 放弃（架构假设完全相反） |
| 上游 QEMU 9.x + 重新移植 Ranchu | 中低 | 极高 | 放弃 |
| `libkrun` + 重建 Android 设备模型 | 中低 | 极高 | 不作为主线 |
| `krunkit` + Docker + Redroid | 不满足官方 AVD 目标 | 低 | 保留为即用补充方案 |
| **Android Emulator fork 薄补丁 + 独立 Gunyah backend** | **高** | **中高** | **主线推荐**（必要时允许最小驱动扩展作为退路） |

## 3. 核心架构与关键不变量

```text
Android Emulator launcher (显式 ERHAI_ACCEL=gunyah 优先)
        │
        ▼
Android QEMU fork (锁定 37.3.10 / BuildId 16970787)
   ┌────┴──────────────────┐
   │                       │
Ranchu board        Gunyah accelerator
   ├── MachineLayout    ├── vCPU threads & BQL
   ├── Guest DTB        ├── Run / MMIO dispatch
   ├── Devices          ├── Kick / pause / resume
   └── IRQ routes       └── shutdown
        │
        ▼
   Gunyah VM layer (IOKit ABI / RAM backing / RM DTB / trampoline / doorbell router)
        │
        ▼
   Sm8750Gunyah driver
```

### 3.1 VM 生命周期状态机

```text
UNINITIALIZED
  ──Create(ram_size, reserved_va)──► RAM_BACKED
  ──(QEMU 装载 kernel/ramdisk/Guest DTB/ROM 完成并断言校验)──►
  ──Start(parcel_dtb_offset, parcel_dtb_slot, parcel_buf)──► RUNNING
  ──Stop() / ExitOff / ExitReset / ExitFailed──► DOWN (一次性，不可原地重启)
```

- `Stop` 后连接置 `down = true`，不可复用同一连接执行 QEMU `system_reset`；遇到 `ExitReset` 时 MVP 直接退出并交由 launcher 冷重启。

### 3.2 RAM 所有权与启动时序不变量

1. **禁止在 `AccelClass::init_machine` 中假设主 RAM 已存在**，也禁止先建普通 RAM 再靠 `MemoryListener` 偷偷 `VM_FLAGS_OVERWRITE` 覆盖。
2. **Board 创建主 RAM 时直接接入 Gunyah backing**：
   - 预留固定大小匿名 `host_va`（明确记录由谁预留、谁 unmap、QEMU 是否自动释放该指针）；
   - 调用 `kSm8750GunyahCreate(ram_size, host_va)`；
   - 以 `memory_region_init_ram_ptr(...)` 注册主 RAM `MemoryRegion` 并挂到 `sysmem` 位于 `0x80000000`。
3. **严格偏序**：
   ```text
   Create < 所有 Guest RAM 写入 < 最终 ROM / DTB / bootconfig 装载 < Start < 第一次 vCPU Run
   ```
   不能假定 `arm_load_kernel()` 返回就意味着全部数据已落入 RAM（可能经过 `rom_add_blob*`、`rom_reset`、`machine_init_done` 等路径）。
4. **`Start` 前硬性断言**：校验 `kernel` GPA 处 ARM64 Image magic、Guest DTB magic (`0xd00dfeed`)、initrd 边界、跳板目标与 `kernel_entry` 一致、所有启动范围无重叠，并打印各段 GPA/长度/校验值。
5. **关闭与回收顺序**：阻止新设备请求 → `Stop` 唤醒并等待全部 vCPU 线程及设备异步访问结束 → 关闭 IOKit 连接 → 释放 QEMU `RAMBlock` → 解除 `host_va` 映射。

### 3.3 QEMU vCPU 线程、BQL 与 MMIO 状态机

- **`EVENT_NONE` 不可无脑在底层吞掉**：驱动在 `EVENT_NONE` 时保留原 `resume`（`e.value = resume`），QEMU 每次收到 `None` 都需检查退出请求和 CPU work queue，同时保存未消费的 MMIO read 返回值。

| 上一次事件 | 下一次 `Run` 传入 `value` |
| --- | --- |
| 初始 | `0` |
| `Read` | MMIO read 结果（未使用高位清零） |
| `Write` | `0` |
| `None` | 驱动返回的原始 `value` |
| `Exit` | 不再调用 `Run` |

- **锁与同步顺序**：绝不持有 BQL 进入阻塞 `Run`：
  `检查 CPU work / stop` → `释放 BQL` → `IOConnectTrap2(Run)` → `返回用户态` → `按需获取 BQL / 设备同步锁` → `执行 MMIO（校验 width、地址溢出、小端序、MemTxResult）` → `保存 response` → `处理暂停/退出/pending work`。
- **MMIO 事务失败**：Gunyah ABI 无任意同步异常注入接口，须显式定义未映射/失败访问策略（记录错误并决定终止 VM 或按平台约定返回）。
- **EL2 是 vCPU 电源状态唯一事实来源**：所有配置的 vCPU 均应启动对应线程进入 `Run`，避免沿用 TCG `halted` 判断导致 secondary CPU 无法响应 PSCI `CPU_ON`。

### 3.4 vCPU Kick / Pause / Resume（关键风险）

QEMU 需要 `qemu_cpu_kick()`、`pause_all_vcpus()`、`resume_all_vcpus()` 和 `run_on_cpu()`。但现有 `Sm8750Gunyah` 没有独立的非破坏性 `Kick(vcpu_idx)` 接口：
- **死锁风险**：主线程持 BQL 调 `pause_all_vcpus()` 等 vCPU 返回，vCPU 阻塞在 WFI 的 `Run` 中，guest 等设备中断，设备线程等 BQL。
- **验证路径（M1B）**：实测定向 POSIX 信号能否可靠打断处于 WFI 和满载态的 `THREAD_ABORTSAFE` 等待、返回后是否保留状态且不销毁 VM。
- **退路**：如果信号方案不可靠，宁可向 `onepluspad-2pro-macos` 提一个极小的 `Kick(vcpu_idx)` 驱动 PR，也不在用户态堆脆弱的绕路。

### 3.5 IRQ 路由与 Level-to-Edge 问题

- **不预设伪造完整 `arm_gicv3_gunyah.c`**：若 Ranchu QOM 允许，优先实现极简 GPIO sink 路由器（`target/arm/gunyah.c`）；仅在 Ranchu 强依赖 GIC DeviceState 类型/属性时再包一层最小 QOM 代理。
- **统一编号命名**（严防 double-offset）：明确区分 `spi_index`（DT 里的 SPI 序号，如 `16`）、`gic_intid`（`32 + spi_index = 48`）、`bell_label`（与 `gic_intid` 一致，`48`）。支持稀疏集合，不强制连续 `Range<u32>`。
- **硬性上限校验**：只为**实际挂有设备**的静态 transport 分配 doorbell（警惕 Ranchu 预建空 `virtio-mmio` 槽位）；在 `Start` 前强校验总数 `<= 32`，超限直接失败退出。
- **放弃“通用 `prev_level` 转换器”幻想**：EL2 隐藏了 GIC IAR/EOIR/active/mask 状态，单纯 `0->1` 上升沿在多事件并发时必然丢中断，盲目在读寄存器后补发则会引发中断风暴。必须**按设备审计协议**（详见 [DEVICE-MATRIX.md](DEVICE-MATRIX.md)）：
  - PL011：M1 阶段优先 polling earlycon，不依赖 IRQ；
  - `virtio-mmio`：核实 guest 驱动在一次通知中是否 drain 全部 used ring 并正确处理 ACK/re-enable 竞态；
  - 其他 level 设备（goldfish 等）：在设备模型层结合 pending/ACK 协议显式处理，或禁用非必要中断；
  - MVP 禁用设备热插拔，尽量避免共享 PCI legacy INTx，暂不启用 MSI/MSI-X/ITS。

### 3.6 Guest Boot ABI、双 DTB 与 GPA 布局校验

- **两份 DTB 独立但源自同一份 `MachineLayout`**：
  - **RM DTB**：`/memory` 描述 **boot parcel**（非 Linux 内存！），含 `shm-ram`、`gunyah-vm-config`、doorbell 等 RM 节点；
  - **Guest DTB**：`/memory@80000000` 描述 Linux 可用 RAM，含实际模拟设备与符合固件的 `psci`（如 `compatible = "arm,psci-1.0", "arm,psci-0.2"; method = "hvc";`——须在 M1A/M1C 核实）。
- **MPIDR 与 CPU 映射**：不能未经验证就假设 `QEMU cpu_index == RM resource index == MPIDR Aff0`，M1A/M1C 须逐核打印并核对。
- **位置无关 ARM64 跳板（`< 1 页` 即可，不执着于 32 字节）**：负责设置 `x0 = guest_dtb_gpa`、`x1..x3 = 0` 并跳转至 `kernel_entry_gpa`（常规实现约 40 字节）。M1A 先用诊断 payload 打印 `CurrentEL`、`SCTLR_EL1`、`MPIDR_EL1`、`CNTFRQ_EL0`、`CNTVCT_EL0`，核实入口状态符合 ARM64 Linux boot protocol。
- **集中式 GPA Layout Validator**：显式审计 `loader_start`、kernel/initrd/DTB、PCI ECAM/MMIO window、high MMIO aperture、`goldfish_address_space`、32-bit GPA 截断与 DMA mask（注意 `2 GiB base + 2 GiB RAM = 4 GiB`，任何尾部扩展都会跨过 4 GiB 边界！）。

### 3.7 不支持的 QEMU 操作（MVP 显式拒绝，不静默降级）

启动前若检测到以下配置，直接拒绝启动并给出清晰原因：
- Quick Boot / VM Snapshot 保存恢复；
- `QuickbootFileBacked`、`mem-path` 或任何 file-backed RAM；
- RAM resize / balloon / discard；
- 设备热插拔；
- 超过 8 vCPU 或超过 32 个已分配 doorbell。

*(注：仅在命令行加 `-no-snapshot` 不能证明已关闭所有 file-backed RAM 路径，必须在 M0 审计 Android Emulator 的 feature negotiation 与 RAM 分配代码。)*

## 4. 图形子系统：拆分 Renderer 与 Transport

**纠正旧假设**：`-gpu swiftshader_indirect`（且该模式在 `37.3.10` 中需先核实可用性）只决定“谁在宿主做渲染”，**不代表“零共享显存映射复杂度”**。命令提交、缓冲区共享和 fence 仍可能经过 `virtio-gpu` / `goldfish-pipe` / `ASG` + `gfxstream`。

### 4.1 Renderer × Transport 矩阵（M0 审计填充）

| Transport 与分配器 | 是否要求动态 GPA 映射 | 依据 |
| --- | --- | --- |
| `pipe` + ranchu gralloc（**目标镜像默认**） | **是** | 每个图形缓冲区都调用 `GoldfishAddressSpaceHostMemoryAllocator::hostMalloc`（goldfish `hals/gralloc/allocator.cpp:586`），宿主再映射进 guest |
| `asg` / `virtio-gpu-asg` | 是 | ASG 的环形缓冲区经宿主内存共享 |
| Host Vulkan，包括 `GuestAngle` | 是 | host-visible 内存经 `kBlobMemHost3d` + `kBlobFlagMappable` 映射（`ResourceTracker.cpp:3134`） |
| **`virtio-gpu-pipe` + minigbm，关闭 Vulkan（采用）** | **否（HVF 上已实测）** | 见下文 |

这条路径为什么不需要映射：

1. `VirtioGpuPipeStream` 和 minigbm 的普通资源都以 guest 内存为 backing，靠 `TRANSFER_TO_HOST` / `TRANSFER_FROM_HOST` 拷贝。
2. minigbm 只有在设备同时提供 `RESOURCE_BLOB` 和 `HOST_VISIBLE` 时才可能使用 blob（`virtgpu_virgl.c` 的 `virgl_bo_create`）。
3. 这两项能力由 QEMU 的 `virtio-gpu` 决定（`hw/display/virtio-gpu.c:225` 与 `virtio-gpu-pci.c` 的 host-coherent BAR）。Gunyah 后端不声明它们，guest 就无法请求映射，而不是依赖 guest 自觉不用。

目标镜像（API 37.0 r7）的情况（[`m1c-graphics.log`](evidence/m1c-graphics.log)）：

- 自带 minigbm allocator、`mapper.minigbm` 和 `virtio-gpu.ko`，可用 `androidboot.hardware.gralloc=minigbm` 切换。launcher 开启 `Minigbm` 时会传入它，并把 transport 强制改为 `virtio-gpu-pipe`（`main-common.c:1881`）。
- 镜像没有声明支持 `Minigbm`，所以默认不走这条路径，但用 `-feature Minigbm,-Vulkan,-GuestAngle` 强制开启后可以正常启动。
- guest 内没有找到软件 Vulkan 库，渲染由宿主端 SwiftShader 完成。

**实测（2027-01-01，Mac mini，HVF，同版本模拟器与镜像；证据见 [`m0-render-map.md`](evidence/m0-render-map.md)，随 [PR #2](https://github.com/stmtc233/erhai-android-emulator/pull/2) 提交）：**

| 配置 | 启动完成时 `hv_vm_map` 次数 | 全部操作后 |
| --- | ---: | ---: |
| 默认参数 | 9 | 20 |
| 只加 `-gpu swiftshader` | 9 | 19 |
| **`-gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle`** | **1（主 RAM）** | **1** |
| `-gpu host`，特性开关同上 | 1（主 RAM） | 1 |

- 实验组冷启动 5 次结果一致，桌面、APK 安装与运行、GLES、视频和旋转均正常。
- 起作用的是 transport 和 gralloc，不是渲染器。宿主 GPU 渲染同样不需要动态映射，这对 M3 有利。
- 官方二进制仍声明 blob 与 host-visible 能力，实测中未被使用。Gunyah 后端仍不声明。

代价：依赖 Vulkan 的应用不可用，`HardwareDecoder` 被关闭；测试动画约 30 fps，默认配置约 55 fps（两台 VM 同时运行，仅供粗看）。

局限：这是 HVF 上的观测，没有在 Gunyah 上运行 Android；摄像头、音频、多显示器和长时间运行未测。

**问题 4 的结论**：已证实存在一条可用的软件渲染路径，不需要动态 GPA 映射。

### 4.2 动态 GPA 映射审计（提前至 M0）

在锁定源码后立即审计 `hv_vm_map/unmap/protect`、`address_space_map/unmap`、`mapUserBackedRam/unmapUserBackedRam`、`goldfish_address_space`、`AddressSpaceDevice`、`AddressSpaceSharedSlotsHostMemoryAllocator`、`virtio_gpu`、`RESOURCE_MAP_BLOB` 等入口，区分三类需求：
1. 已有共享 RAM 内的 GPA → HVA 翻译（当前 ABI 可支持）；
2. 已有共享 RAM 内划固定 buffer（原理上可支持，仍需核实 guest 发现/cacheability/lifecycle）；
3. **把任意新 host allocation 动态映射进 Guest GPA**（当前 ABI **不支持**）。

### 4.3 硬件图形加速（M3）策略

不提前押注单一方案（也不写死 512 MiB carveout 或预设 TurnipMetal 必然可用）。根据 M0/M2C 实证在以下选项中择优：
1. 直接复用既有无动态映射 transport；
2. 测量峰值后在共享 RAM 尾部配置可变大小的固定 carveout（前提是 guest 驱动与 host allocator 均支持外部 backing）；
3. staging / 显式 copy；
4. 适配 host graphics allocator；
5. 必要时扩展 `Sm8750Gunyah` 的内存映射能力。

**结论：选 1，不需要固定 carveout，也不需要改驱动。** 软件渲染所用的 transport（`virtio-gpu-pipe` + minigbm，不声明 blob 与 host-visible）原样接到宿主 GPU，客户机缓冲仍靠拷贝传输。平板实测（`c3dc1bd`，API 37、2 GiB、4 vCPU；[`m2b-avd.log`](evidence/m2b-avd.log)、[`m2b-memory.log`](evidence/m2b-memory.log)）：

| 渲染方式 | 客户机 GLES | 滑动每帧中位数 | 结果 |
| --- | --- | --- | --- |
| `auto`：ANGLE + KosmicKrisp（Adreno 830） | 3.1 | 16–26 ms | **采用** |
| `host`：系统 OpenGL | 3.0 | 5–16 ms | WebView 145 申请 3.1 失败后崩溃，官方模拟器也一样 |
| `swiftshader`：软件渲染 | 3.1 | 32–53 ms（刚启动完更慢） | 可用，占 5–6 个核心 |

- 30 分钟打开应用 657 次，没有崩溃和 ANR；内存由 2.6 GB 升到 3.26 GB，最高 3.3 GB。结束时仍在缓慢增长，更长时间是否封顶未知。
- 26 张图形测试图与软件渲染相比，21 张完全一致，其余每个通道最多差 2。三种 fence 约 19 万帧全部正确，H.264 视频 300 帧全部正确。
- 官方 `auto` 在无窗口时改用软件渲染。Gunyah 下不区分窗口，无窗口测试和日常使用走同一条路径。
- 关闭 Vulkan 功能后，gfxstream 不再告诉 Vulkan loader 驱动在哪里，ANGLE 因此启动失败；后端补设 `VK_ICD_FILENAMES`。
- 不能用 `-gpu host` 加环境变量强开 ANGLE：截图全黑，且显存随滚动上涨直到分配失败。正式的 `auto` 没有这两个问题。
- 代价不变：客户机没有 Vulkan，也没有 ASTC 扩展。

## 5. 明确的非目标（Non-Goals）

- 不实现 `Hypervisor.framework` 或 `Virtualization.framework` 兼容垫片。
- 不支持 Quick Boot 快照保存/恢复。
- 不支持 GDB stub / 单步调试 guest 内核。
- 不支持嵌套虚拟化。
- 不支持 x86_64 或非 macOS 宿主。
- 首阶段不承诺全量 Android Studio 插件（如 Layout Inspector）兼容，先聚焦冷启动 → ADB → 安装/运行/调试简单 APK。

## 6. 运行时 ABI 与社区分发架构

- **薄补丁仓库**：仅保存 `patches/`、`scripts/`、文档与测试；AOSP `external/qemu` 按锁定的 `Pkg.Revision` + `Pkg.BuildId`（`37.3.10 / 16970787`）拉取。
- **两阶段分发**：
  1. **开发与早期测试期**：发布**独立完整运行目录**（例如 `~/Library/Android/erhai-emulator/37.3.10-16970787/`，内含匹配的 `emulator`、`qemu/`、`lib64/`、`lib/`），不修改用户现有官方 SDK；（预览版的实际做法：只发布本项目编译的文件，在用户本机复制官方模拟器并叠加，见 `release/`；）
  2. **成熟期**：仅在完成 `otool -L/-l`、`nm -u`、SHA256、Qt framework/plugin 版本与运行时加载核验后，才考虑提供原位替换脚本（严格核验 `source.properties` + 关键动态库哈希、备份 `*.orig`、`--uninstall` 回滚）。（实际做法：SDK 里只换启动文件 `emulator/emulator`，由它启动独立目录里的补丁版；不换任何库，所以不需要上述核验。Android Studio 因此能直接使用，`uninstall.sh` 还原。）
- **显式选择优先**：开发期用 `ERHAI_ACCEL=gunyah` 等显式开关；后续再完善基于真实 `IOServiceOpen` 探测的 `-accel auto` 与 `emulator-check accel`。
- **最小权限签名**：不盲目照搬官方二进制的全部 entitlement，仅保留实测必需项，并在 CI/文档中固化 `codesign --verify --strict` 检查。
