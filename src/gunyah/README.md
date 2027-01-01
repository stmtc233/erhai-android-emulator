# Gunyah 驱动层（C）

`gunyah-vm.h` 是接口，实现在 `gunyah-vm.c`。C99，只依赖 IOKit、pthread 和 libc，程序需要 entitlement `com.apple.security.hypervisor`。

```sh
cc -std=c99 -Wall -Wextra -c gunyah-vm.c     # 链接时加 -framework IOKit
```

与驱动通信的部分和 RM 设备树移植自 `onepluspad-2pro-macos` 1.2.0 的 `userland/virt/gunyah`（BSD-2-Clause-Patent，与 GPL-2.0 兼容，原文见 `LICENSE.BSD-2-Clause-Patent`）。

## 地址约束

| 区域 | 大小 | 对齐 | 范围 |
| --- | --- | --- | --- |
| GICD | 64 KiB | 64 KiB | 1 GiB 以下 |
| GICR | 每个 vCPU 128 KiB，连续 | 64 KiB | 1 GiB 以下 |
| image | 4 MiB：跳板 2 MiB，RM 设备树 2 MiB | 2 MiB | 1 GiB + 2 MiB 到 64 GiB |
| RAM | 2 MiB 的倍数 | 2 MiB | 同上 |

四者不能重叠。1 GiB 处的一页归 RM。1 GiB 以下、GIC 以外的访问都作为 MMIO 交给调用方。**1 GiB 及以上没有映射的地址不会退出到宿主**：客户机收到同步外部中止（实测到 `0x3ffffff0` 正常，`0x40000000` 起全部中止，包括 32 GiB 和 60 GiB），所以设备和 PCI 窗口都必须放在 1 GiB 以下。GIC 的对齐是 GICv3 架构的要求；参考 crate 把 GICD 紧贴在 GICR 下面，这只是它的习惯：QEMU `virt` 的 GICD `0x08000000`、GICR `0x080a0000` 实测可用。

guest 不能用带回写的指令（如 `str x0, [x1], #8`）访问 GIC 或 MMIO，否则该 vCPU 的 `Run` 返回 `0xe00002c7`。

## RM 设备树

RM 用它建 VM，guest 看不到；guest 的设备树由调用方另外提供，两边的 GIC、CPU 和中断必须一致。

| 节点 | 作用 |
| --- | --- |
| `memory` | image 的位置，RM 按这个名字找 |
| `interrupt-controller@…` | GICD 与 GICR 的位置 |
| `cpus/cpu@N` | vCPU 数 |
| `psci` | 没有它，vCPU 就没有 PSCI |
| `gunyah-vm-config/memory` | image 的位置和大小；从第 0 字节开始执行 |
| `gunyah-vm-config/interrupts`、`vcpus` | 指向 GIC 与 `/cpus`；`affinity = "proxy"` 表示由宿主线程运行 |
| `vdevices/shm-ram` | 整块 RAM，靠标签 `0x52414d` 与驱动共享的内存对应 |
| `vdevices/bell-N` | 每个 doorbell 一个，`label` 是 INTID，`interrupts` 是 SPI 序号，上升沿。编号可以不连续，最多 32 个，多出的会被驱动静默忽略 |
