# 路线图（Roadmap）

核心原则：**先取证排雷，再做最小硬件门禁；把最具颠覆性的风险（vCPU kick、IRQ、动态 GPA 映射）全部前置到写 QEMU accelerator 之前。**

---

## M0：源码与运行环境取证（不写 accelerator）

- [x] 平板确认运行完整 `onepluspad-2pro-macos >= 1.2.0`（`ioreg` 可见 `Sm8750Gunyah`）。
- [x] 锁定 `37.3.10 / BuildId 16970787` 对应 AOSP manifest 及所有相关 repo git SHA（见 [PR #3](https://github.com/stmtc233/erhai-android-emulator/pull/3)）。只有 `external/qemu` 的 `112a5c5e` 有 BuildId 直接证明，其余 62 个仓库按发布时间推断。
- [ ] 核实目标 `external/qemu` 中真实的 machine、accelerator、RAM 分配、ROM 装载与 CPU 初始化调用链。
- [ ] （已完成地址表与设备清单，实际主板为 `virt`；high aperture 与 DMA mask 待 M1C）提取真实 GPA map、所有隐含地址（PCI ECAM/MMIO、high aperture、32-bit 截断与 DMA mask）以及实际设备与 SPI 数量，填满 [DEVICE-MATRIX.md](DEVICE-MATRIX.md)。
- [x] 审计 `QuickbootFileBacked` / `mem-path` 等全部 file-backed RAM 路径，确认仅禁用快照还不够。（macOS 默认关闭，启动前仍需检查，见 DESIGN 1.3）
- [ ] 固定一个目标 AVD 与 system image，提取并记录 `kernel-ranchu` 格式/版本、page size（4 KiB / 16 KiB）、built-in vs vendor ramdisk 模块、cmdline、bootconfig、`androidboot.hardware`、`fstab`、ADB 通道（pipe vs vsock）。
- [x] （已在 HVF 上实测，见 DESIGN 4.1）**提前审计图形动态 GPA 映射**：追踪 `hv_vm_map`、`address_space_map`、`mapUserBackedRam`、`goldfish_address_space`、`AddressSpaceSharedSlotsHostMemoryAllocator`、`virtio_gpu`、`RESOURCE_MAP_BLOB` 等入口，确定至少一条软件渲染路径是否需要动态 stage-2 映射。
- [x] 编译未修改的 Emulator 并核验运行时动态库与 Qt 一致性（见 PR #3）：在 Mac mini 上编译通过，经 HVF 启动 API 37 AVD 进入 Launcher。
- [x] 用最终签名方式（最小 entitlement）实测完成 `IOServiceOpen` → `Create` → `Start` → `Run` → `Stop`。

**门禁**：确认内存模型、IRQ 预算（`<= 32`）和软件渲染 transport 至少各存在一条可实施方案。

---

## M1A：Gunyah 最小硬件验证（复用现有 Rust crate）

> **不重新造 C 版 IOKit 轮子**：直接复用 `onepluspad-2pro-macos/userland/virt/gunyah` 验证硬件与 Guest 契约，QEMU 集成时再移植为 C。

- [x] 1 vCPU、小容量 RAM，运行位置无关 ARM64 诊断 payload。
- [x] 验证 MMIO read/write 与共享 RAM 可执行。
- [x] 通过诊断 payload 打印 `CurrentEL`、`SCTLR_EL1`、`MPIDR_EL1`、`CNTFRQ_EL0`、`CNTVCT_EL0`，核实固件入口状态符合 ARM64 Linux boot protocol。
- [x] 重复创建、销毁 VM 验证稳定性。

**门禁**：基础 ABI、入口状态与 RAM backing 正确。

---

## M1B：中断与生命周期专项验证（关键 Go/No-Go）

- [x] **非破坏性 vCPU kick**（需使用特殊入口，见 DESIGN 1.4）：在 WFI 阻塞和满载两种状态下定向发信号，确认 `Run` 及时返回、保留状态（不销毁 VM）且可恢复 `Run`；在 2 / 4 / 8 vCPU 下验证 `pause_all` / `resume_all`。
- [ ] 核实 `EVENT_NONE` 保留 `value` 的边界行为。（仅源码核实；实测未能触发该情况）
- [x] Doorbell 专项测试：百万级连续触发、guest mask/unmask、单次 ISR 期间双事件到达、通知与 ACK 并发、多 vCPU IRQ affinity 变化。
- [x] 验证 32 个 doorbell 边界行为与 `Stop` 时所有 vCPU 可靠退出。
- [x] 验证 Guest `Off` / `Reset` / `Failed` 退出码。

**门禁**：确认能否维持“无需修改宿主内核”。若信号无法可靠实现非破坏性 kick，在此阶段即向 `onepluspad-2pro-macos` 提最小 `Kick(vcpu_idx)` PR，避免后期返工。

---

## M1C：官方 Android `kernel-ranchu` 启动

- [x] 装载真实目标 AVD 的 `kernel-ranchu`，生成独立但源自同一 `MachineLayout` 的 RM DTB 与 Guest DTB。
- [x] 逐核打印并核对 MPIDR、`cpu_index` 与 RM 资源顺序；核实 `psci` conduit（`hvc`）与 architected timer PPI。
- [x] PL011 earlycon 输出（优先 polling，不依赖 IRQ）。
- [x] 挂载极简 initramfs 进入用户态，执行主动 `poweroff` / `reboot`。

**门禁**：所有配置 CPU online、timer 正常、进入用户态、guest 主动关机成功（不再以“打印 Linux banner”作为终点）。

---

> **M1C 结果（2027-01-01）**：启动验证通过。RAM 分配受碎片影响，重启后恢复正常；长时间使用后的稳定性仍在观察，见 DESIGN 1.4。

---

## M2A：QEMU accelerator 集成

> 代码在 `src/` 和 `patches/`，已在 macOS 上编译通过。不启用 Gunyah 时，HVF 路径在 Mac mini 上仍能启动 API 37 AVD。平板上用 `cb1b376` 的正式包实测（[`m2b-qemu.log`](evidence/m2b-qemu.log)）：
>
> - 1、4、8 vCPU 启动到用户态并正常关机，4 和 8 vCPU 各 5 次；单核从启动到关机 5.2 秒。
> - 4 vCPU 下磁盘和网络同时收发 40 秒，磁盘约 12.3 GiB、网络约 1.6 GiB，0 错误。
> - 两块磁盘和一块网卡共用一条 INTx，0 错误。
> - 8 vCPU 满载下暂停恢复 1000 次，0 错误，响应中位数 8.2 ms，最慢 48.9 ms。
> - 出错时进程卡住不退出的问题已在 `f841d33` 修改，正式包复测全部通过。
> - 磁盘和网络持续收发 5 分钟，磁盘 84.9 GiB、网络 11.2 GiB，0 错误。
>
> IRQ 路由与 vCPU 循环合在 `target/arm/gunyah.c` 一个文件里，没有单独的 `hw/intc/gunyah-irq.c`。

- [x] Board 创建主 RAM 时直接接入 Gunyah backing（`memory_region_init_ram_ptr`），建立 `Start` 前数据完整性断言。
- [x] 实现 vCPU 线程、BQL 释放/获取与严格 MMIO 分发及错误策略。
- [x] 实现极简 IRQ router（`target/arm/gunyah.c` 或必要时的最小 QOM 代理），强制校验 doorbell `<= 32`。
- [ ] 显式拒绝快照、file-backed RAM、RAM resize/balloon/discard、设备热插拔（第一版已写快照、file-backed RAM 和动态映射；balloon/discard 与热插拔尚未处理）。
- [x] 用 QEMU 跑通与 M1C 相同的测试 Linux，并进行 `virtio-blk` 高队列深度读写与 `virtio-net` 持续收发压测。

**门禁**：QEMU 设备模型与 Gunyah vCPU 稳定协作，无死锁、无永久 pending、无无界中断风暴。

---

## M2B：官方 Android AVD（无图形诊断优先）

> 平板实测，API 37（`google_apis_playstore`、arm64-v8a）、2 GiB、4 vCPU、`-gpu swiftshader`、无窗口（[`m2b-avd.log`](evidence/m2b-avd.log)）：
>
> - 正式包 `55e5402` 连续 5 次冷启动和关机全部成功。`boot_completed` 为 18.5–21.7 秒，关机 7.3–9.0 秒，返回码 0，没有残留进程。全新 AVD 的首次启动为 34.4 秒（临时副本）。
> - SELinux 为 Enforcing。`adb shell` 60/60 成功，64 MiB 推送后哈希一致，APK 安装和 instrumentation 通过（临时副本）；重启后应用和数据仍在。
> - 2 GiB 偏紧：启动后约 15 秒内 `lmkd` 杀 9–14 个后台进程。
> - 滑动列表的帧时间中位数：刚启动完 46–77 ms，空闲 3 分钟后 27–38 ms。空闲时模拟器约占一个核心的 10%。
> - 30 分钟轻度使用：第一次约 21 分钟后模拟器进程消失，原因是 `Minigbm` 与 `RefCountPipe` 同开时泄漏画面（见 DESIGN 1.4）。关闭 `RefCountPipe` 后通过，打开应用 447 次，内存最高 3.15 GB。
> - 早期 18 次关机中有 2 次卡住不退出，之后没有再出现，原因未查明。

- [x] 使用锁定的单个 API 与 system image，保留完整 ramdisk 与 bootconfig。
- [x] 验证分区正确挂载、`first_stage_init` 完成、SELinux 处于正常模式。
- [x] 验证 ADB online、`adb shell` 稳定、基础 APK 安装与 instrumentation。

*(注：“无图形”为诊断阶段，不预设所有官方镜像可在缺失图形服务时走完完整 boot。)*

---

## M2C：软件渲染（首个产品 MVP）

> 平板实测（`c3dc1bd`）：软件渲染冷启动加关机 5/5 成功，开机 48–61 秒，关机 8–10 秒，没有残留进程和 panic。jdb 附加、断点、变量、单步和断开全部通过。Android Studio 界面的实测见下。

- [x] 锁定实际可用的 renderer 与兼容 graphics transport（依据 M0 审计结论），明确全部 GPA backing。
- [x] 验证 SurfaceFlinger 正常、`sys.boot_completed=1`、Launcher 亮屏。
- [x] 验证简单 APK 安装运行与多次冷启动/退出（软件渲染和显卡各 5 次，另有一次开机前就因分配不到内存失败，重试成功）。
- [x] 在 Android Studio 界面里验证 Run。
- [ ] 在 Android Studio 界面里验证 Debug。

> Studio 实测（2027-01-02，AI-262.10968.63，平板开机约 4 分钟）：点 Run 后，Studio 从 SDK 路径启动到补丁版，分到 2048 MiB；模拟器报告 44 秒开机完成，约 80 秒 adb 可用，应用安装并打开，画面嵌在 Studio 里，打开系统设置并滑动正常，gRPC 没有报错。启动期间 adb 有约 1 分钟报 `device unauthorized`，自行恢复，原因没查。重启前（开机约 3 小时）连续 20 次都因分不到内存失败。Studio 的命令行：`emulator -netdelay none -netspeed full -avd … -qt-hide-window -grpc-use-token -idle-grpc-timeout 300`。
>
> 不改 SDK 的另一条路：在 AVD 目录的 `user-settings.ini` 里写 `emulatorBinary=<绝对路径>`（依据 Studio 的 `EmulatorCommandBuilder`），但每个新 AVD 都要写，也没有从界面试过，所以没有采用。

*(注：Layout Inspector 等外围 IDE 工具属于后续生态兼容测试，不阻塞 MVP 验收。)*

---

## M3：硬件图形加速调研与实现

> 已实现：复用 M2C 的 transport，由 ANGLE + KosmicKrisp 用 Adreno 830 渲染，GLES 3.1，不改驱动。启用 Gunyah 时不加参数就走这条路径。数据见 DESIGN 4.3。

- [x] 复用既有无动态映射的 transport。固定 carveout、host allocator 适配和扩展驱动内存映射因此都不需要。
- [x] 验证宿主机图形 API 的 fence 与渲染正确性（ETC2 正确；客户机没有 ASTC 扩展）。
- [x] 带窗口运行、旋转、视频、相机预览和正常退出。
- [x] 30 分钟连续使用，没有崩溃和 ANR。

**遗留**：更长时间的内存增长、2 GiB 分配失败（最快开机 36 分钟后出现，时有时无，等待上游 issue #1339 改驱动；见 DESIGN 1.4）、点窗口关闭按钮退出。

---

## M4：社区分发与生态联动

> 首个预览版用 `3f9d580` 已测过的文件打包，没有为它重新编译。与原计划不同：只分发本项目编译的文件，由 [`install.sh`](../release/install.sh) 叠加到用户自己的官方模拟器副本上，而不是分发完整目录。这样包只有约 23 MB，也不用再分发 Google 的其余文件。对应源码作为单独的附件一起发布，清单见 [`SOURCES.md`](../release/SOURCES.md)。

- [x] 一键安装脚本 [`get.sh`](../get.sh) 和多版本分发：按 BuildId 选包，版本不符时另外下载官方版本。做法见 [`VERSIONS.md`](VERSIONS.md)。
- [x] GitHub Actions 发版流程 [`release.yml`](../.github/workflows/release.yml)：编译、打包、准备对应源码、建草稿 Release。首次试跑（2027-01-02，提交 `e473bb4`）成功，没有编译缓存时全程 89 分钟，其中编译 75 分钟；打包、源码和上传 5 分半。步骤见 [`VERSIONS.md`](VERSIONS.md) 的“发版”。`0.1.0-preview.2` 从 main（`4716bd4`）编译，有缓存时全程 17 分钟；在平板上启动两次都进桌面（33 秒、19 秒，开机 1 小时 46 分后），Gunyah 加速，Adreno 830 渲染，adb 和关机正常。**待验证**：启动时会弹窗建议至少 16384 MiB 内存，不影响使用，原因没查；多个 AVD 的选择菜单没有在平板上试过。
- [ ] 先以**独立完整运行目录**（含匹配的 `emulator`、`qemu/`、`lib64/`、`lib/`）提供可复现 GitHub Actions ARM64 构建产物与 SHA256。
- [x] SDK 原位替换与一键还原：只换启动文件 `emulator/emulator`，不换 Qt 和动态库，所以不用核验两边的库是否相容。平板上实测：还原后 SDK 与安装前逐字节一致。
- [ ] 接入启动器自动探测（基于真实 `IOServiceOpen` 能力探测，显式开关 `ERHAI_ACCEL=gunyah` 保留优先）。
- [ ] 扩展 API 34–37 AVD 与 8 GB / 12 GB / 16 GB 机型兼容矩阵。
- [ ] 向 `onepluspad-2pro-macos` 社区同步成果与驱动改进建议。
