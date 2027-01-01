# 源码布局

针对 `external/qemu` 提交 `112a5c5e7954e4d34831d853476da67f35bc2967`（37.3.10 / BuildId 16970787）。

| 位置 | 内容 |
| --- | --- |
| `src/gunyah/` | 驱动层 C 库，不依赖 QEMU；放进源码树的 `accel/gunyah/` |
| `src/qemu/` | QEMU 侧的新文件：加速器、vCPU 循环、MMIO、中断到 doorbell 的路由 |
| `patches/` | 对现有文件的改动：`cpus.c`、`virt.c`、`cpu.c`、`main.cpp`、`main-emugl.cpp`、`virtio-gpu-pci.c` 和构建配置 |

```sh
scripts/apply.sh <external/qemu 目录>      # 提交不符时拒绝执行
```

构建后用 `ERHAI_ACCEL=gunyah` 启动才会启用；不设置时行为与原版相同，设置后也不会回退到其他加速器。`qemu-system-aarch64` 需要 `com.apple.security.hypervisor` entitlement。

## 第一版的限制

- 客户机重启会退出模拟器，需要重新启动；不支持快照。
- 最多 8 个 vCPU、32 个 doorbell，RAM 必须是 2 MiB 的倍数，不支持文件后备。
- 不创建 `goldfish_address_space` 设备，也没有 PCI 高地址窗口（原因见 [DESIGN 1.4](../docs/DESIGN.md)）。
- 没有 MSI，所有 virtio-pci 设备共享 4 条 INTx。
- 运行期间不能把宿主内存映射给客户机。设备要求映射时直接报错退出，所以启用 Gunyah 时默认加上 `-gpu swiftshader -lowram` 和 `-feature Minigbm,-Vulkan,-GuestAngle,-RefCountPipe`，命令行和 `ANDROID_EMULATOR_FEATURES` 可以覆盖。
- `Minigbm` 不能和 `RefCountPipe` 同时开，否则渲染库不释放画面，每次切换应用都会多占内存（原因见 [DESIGN 1.4](../docs/DESIGN.md)）。
