# erhai-android-emulator

在 [onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos)（`>= 1.2.0`，SM8750 / 骁龙 8 至尊版）上，通过高通 **Gunyah** 虚拟化层（`Sm8750Gunyah` IOKit 驱动）为 **Android Studio 官方模拟器（Android Emulator / `qemu-system-aarch64`）** 提供原生 ARM64 硬件加速。

> **状态**：预览版。官方 API 37 AVD 已能在平板上通过 Gunyah 运行，由 Adreno 830 渲染（GLES 3.1），带窗口和无窗口均可，30 分钟连续使用没有崩溃。开机约半小时后经常分不到 2 GB 内存而启动失败，要换小内存、等待或重启平板。装好后可以直接在 Android Studio 里启动和 Run。

## 下载和安装

需要一加平板 2 Pro、`onepluspad-2pro-macos` 1.2.0 或更高版本，以及装好 Android SDK（装 Android Studio 就有）和 arm64 系统镜像。在终端里运行：

```sh
curl -fsSL https://raw.githubusercontent.com/stmtc233/erhai-android-emulator/main/get.sh | bash
```

然后就可以在 **Android Studio** 里用：在设备管理器启动 AVD，或直接点 Run。不用 Studio 时，新开一个终端窗口，在任何目录运行：

```sh
erhai-emulator
```

有多个 AVD 时会列出来选，直接回车就是上次那个；只有一个就直接启动。也可以照旧用 `-avd 名字` 指定。

脚本会按 SDK 里官方模拟器的版本选安装包。目前支持 **37.3.10（BuildId 16970787）**；SDK 里是别的版本也没关系，脚本会在你接受 Google 的条款后，另外下载受支持的官方版本（约 420 MB）。

安装包约 23 MB，只含本项目编译的文件，不含 Google 的系统镜像。脚本把官方模拟器复制一份，在副本上打补丁并签名：不需要 root。SDK 里只把 `emulator/emulator` 这一个文件换成启动补丁版的脚本（原文件留在旁边，卸载时还原），另外在 `~/.zshrc` 里加一行 PATH。不想动 SDK，安装时设 `ERHAI_NO_STUDIO=1`。再运行一次就是更新；**SDK Manager 更新模拟器后要再运行一次**。AVD 建议选 API 37、RAM 2048 MB。卸载运行 `~/Library/Android/erhai-emulator/uninstall.sh`。

手动安装、已知问题和英文说明见 [release/README.md](release/README.md)，多版本的做法见 [docs/VERSIONS.md](docs/VERSIONS.md)，源码与许可见 [release/SOURCES.md](release/SOURCES.md)。

## 为什么不做 `Hypervisor.framework` 兼容垫片？

`onepluspad-2pro-macos` 运行在 EL1，EL2 由高通签名的原厂 Gunyah 固件占用且无法替换。实测本机 Android Emulator（`Pkg.Revision=37.3.10` / `Pkg.BuildId=16970787`）的 `qemu-system-aarch64` 导入了 23 个 `hv_*` 符号，且**零个 `hv_gic_*` 符号**——它在 HVF 下由用户态自行模拟 GIC，并通过 `hv_vcpu_{get,set}_reg` / `sys_reg` / `simd_fp_reg` 读写 vCPU 内部状态。

而 Gunyah EL2 在固件层强制接管了 GICv3、Timer 和 PSCI，不提供 vCPU 寄存器读取与系统寄存器读写能力，也要求启动前固定内存布局。因此纯 `Hypervisor.framework` 垫片在物理上无法支撑未修改的 Android Emulator。

## 当前验证状态

| 能力 / 假设 | 当前状态 |
| --- | --- |
| `Sm8750Gunyah` 驱动 ABI 与权限模型 | 已源码核实 |
| 单一共享 RAM 固定布局（启动时 `MEM_SHARE`） | 已源码核实 |
| 重签名二进制在 SIP 开启下无 root 调用驱动 | 已实机验证 |
| 不销毁 VM 的非破坏性 vCPU kick / pause | 已实机验证，无需改驱动（需特殊入口，见 DESIGN 1.4） |
| 目标 `virt` 主板设备拓扑与 32 个 edge-only doorbell 兼容 | 已实机验证（需 20 个，PCI 共享 INTx） |
| 渲染路径避开动态 stage-2 映射 | 已实机验证（`virtio-gpu-pipe` + minigbm，关闭 Vulkan），软件渲染和显卡渲染均可用 |
| ARM64 Android GKI `kernel-ranchu` 启动与关机 | 已实机验证（最多 8 vCPU、2 GiB） |
| 日常使用状态下稳定分配 guest RAM | **未解决**：开机约半小时后 2 GiB 经常分配失败，空闲内存充足时也会。一次开机后的 5 个多小时里，15 次成功 5 次；改用 1536 MiB 后 9 次成功 4 次（上游 [#1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339)） |
| Android Studio 完整集成 | 从 Studio 启动、Run 安装并打开应用、画面显示在 Studio 里，均已实机验证；ADB 和 jdb 断点调试已验证；Studio 的 Debug 按钮待验证 |

## 核心架构（目标：无需修改宿主内核、无需 root）

`onepluspad-2pro-macos v1.2.0` 的 `Sm8750Gunyah` 驱动校验 `com.apple.security.hypervisor` entitlement。已实测：本机重签名的可执行文件在 SIP 开启、没有 root 时可以使用驱动。

本项目采用针对 Android Emulator（锁定 `37.3.10 / BuildId 16970787`）的**薄补丁集**方案，不 fork 整个 AOSP 仓库：

- **独立 Gunyah accelerator**：对接 `Sm8750Gunyah`，在 board 创建主 RAM 时直接提供匿名预留 backing，严格区分 `Create`（分配并覆盖 VA 映射）与 `Start`（flush、`MEM_LEND`/`MEM_SHARE` 提交并启动）。
- **Ranchu board 适配**：将主 RAM 从 `0x40000000` 挪至 `0x80000000`（`2 GiB` 起），boot parcel 放 `0x40200000`，由同一份 `MachineLayout` 生成相互独立的 RM DTB 与 Guest DTB，并以页内位置无关的 ARM64 跳板引导 `kernel-ranchu`。
- **极简 IRQ 路由（`target/arm/gunyah.c`）**：优先提供 `qemu_irq` → Gunyah doorbell 路由器，避免在 EL2 已托管 GICv3 时伪造完整 GIC 设备模型；硬性校验实际 doorbell 总数 `<= 32`。
- **显式启动器选择与两阶段分发**：预览版装在独立目录，由启动脚本设置 `ERHAI_ACCEL=gunyah`；SDK 里只替换启动文件，让 Android Studio 用上它，卸载脚本可还原。

详见 [docs/DESIGN.md](docs/DESIGN.md)、[docs/DEVICE-MATRIX.md](docs/DEVICE-MATRIX.md) 与 [docs/ROADMAP.md](docs/ROADMAP.md)。

## 路线图概览

M0 到 M3 已完成，但 2 GiB 内存分配和 Android Studio 界面两项除外；M4 刚开始。逐项状态见 [docs/ROADMAP.md](docs/ROADMAP.md)。

| 阶段 | 目标 | 关键门禁 |
| --- | --- | --- |
| **M0** | 源码与运行环境取证 | 锁定 BuildId、核实 Ranchu 内存/IRQ 预算与 **gfxstream 动态 GPA 映射审计**、验证重签名访问驱动 |
| **M1A** | Gunyah 最小硬件验证（复用现有 Rust crate） | 诊断 payload 核实 EL/MPIDR/Timer、MMIO 与共享 RAM 可执行 |
| **M1B** | 中断与生命周期专项验证 | 验证 WFI/满载下的非破坏性 vCPU kick、多 vCPU pause/resume、doorbell 竞态与 32 上限 |
| **M1C** | 官方 Android `kernel-ranchu` 启动 | SMP 全核 online、timer 正常、极简 initramfs 进入用户态并主动 poweroff/reboot |
| **M2A** | QEMU accelerator 集成 | RAM backing、BQL/MMIO、IRQ router、virtio-blk/net 压力测试 |
| **M2B** | 官方 AVD 无图形优先 | `first_stage_init`、正常 SELinux、ADB online、`adb shell` 与基础 APK 安装 |
| **M2C** | 软件渲染（首个产品 MVP） | 锁定兼容的 renderer + transport，SurfaceFlinger 正常、`sys.boot_completed=1`、AS Run/Debug |
| **M3** | 硬件图形加速调研与实现 | 基于 M0/M2C 实证在固定 carveout / copy / allocator 适配 / 驱动扩展中择优 |
| **M4** | 社区分发 | 独立完整目录 + 可复现 CI 构建 + 经 ABI/Qt 校验的安装/回滚方案 + API 兼容矩阵 |

## 许可

[GPL-2.0](LICENSE)（与 QEMU 保持一致），`src/gunyah/` 中移植的部分为 [BSD-2-Clause-Patent](src/gunyah/LICENSE.BSD-2-Clause-Patent)。本项目与 Google、高通、一加无关。
