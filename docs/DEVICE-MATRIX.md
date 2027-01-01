# 设备与中断矩阵（Device & IRQ Matrix）

> **用途**：记录锁定版本（`37.3.10 / BuildId 16970787`）的真实设备拓扑、SPI 编号与触发类型，防止超过 `Sm8750Gunyah` 的 **32 个 doorbell 上限**，并指导逐设备的 level-to-edge 审计。
>
> **依据**：`external/qemu` 提交 `112a5c5e7954e4d34831d853476da67f35bc2967`。本页的地址与编号来自源码；标“待实测”的内容尚未在真实 AVD 上确认。

## 更正：实际主板是 `virt`，不是 `ranchu`

Apple arm64 宿主上，launcher 传入 `-machine type=virt`（`android-qemu2-glue/main.cpp:2699`）。`type=ranchu`（`main.cpp:2719`）只用于非 arm64 宿主。因此应审计和修改 **`hw/arm/virt.c`**，`hw/arm/ranchu.c` 的地址与中断表不适用。

## 编号约定（避免 double-offset）

- **`spi_index`**：DT interrupt specifier 中的 SPI 序号（从 `0` 开始）。
- **`gic_intid`**：GIC 中断号，`gic_intid = 32 + spi_index`。
- **`bell_label`**：RM DTB 中 `doorbell` 节点的 `label`，与 `gic_intid` 保持一致（支持稀疏集合）。

## 固定设备（`virt.c` 无条件创建）

| 设备 | MMIO GPA | `spi_index` | `gic_intid` / `bell_label` | DT 触发类型 | MVP 取舍建议 |
| --- | --- | ---: | ---: | --- | --- |
| PL011 UART | `0x09000000` | 1 | 33 | Level | 诊断；先用 polling earlycon |
| RTC (PL031) | `0x09010000` | 2 | 34 | Level | 可不分配（仅闹钟用中断） |
| PCIe INTx A–D | ECAM `0x3f000000` | 3–6 | 35–38 | Level，多设备共享 | 见下文 PCI 方案 |
| GPIO (PL061) | `0x09030000` | 7 | 39 | Level | 可不分配（仅电源键） |
| `goldfish_fb` | `0x0a020000` | 16 | 48 | Level | 待核实目标镜像是否使用 |
| `goldfish_battery` | `0x0a040000` | 17 | 49 | Level | 待核实 |
| `goldfish_audio` | `0x0a030000` | 18 | 50 | Level | 待核实，候选移除 |
| `goldfish-events` | `0x0a050000` | 19 | 51 | Level | 待核实，候选移除 |
| `goldfish_pipe` | `0x0a060000` | 20 | 52 | Level | 是 |
| `goldfish_sync`（仅 Apple） | `0x0a070000` | 21 | 53 | Level | 待核实 |

固定 SPI 共 **13** 个。

## `virtio-mmio`

- 32 个槽位：GPA `0x0a000000 + 0x200 × n`，`spi_index = 32 + n`，`gic_intid = 64 + n`。
- DT 已声明为 **`EDGE_LO_HI`**，与 doorbell 的触发类型一致。
- `virtio-blk-device`（system、cache、userdata、encrypt，以及存在时的 vendor、sdcard）、`virtio-net-device`、`virtio-rng-device` 使用这里的槽位。
- 目标镜像写死了 `a003c00.virtio_mmio`（槽位 30，fstab）和 `a003600.virtio_mmio`（槽位 27，启动参数）。**MMIO 地址不能挪动，空槽也不能靠压缩编号去掉**；只需不为空槽分配 doorbell。

## `virtio-pci` 与 MSI

arm64 下并非所有设备都走 `virtio-mmio`。launcher 会按 feature 增加以下 PCI 设备，MSI-X 向量数为 QEMU 默认值：

| 设备 | 条件 | 默认向量数 |
| --- | --- | ---: |
| `virtio-serial-pci`（logcat、modem、gnss，最多 3 个） | `VirtconsoleLogcat` / `ModemSimulator` / `GnssGrpcV1` | 每个为端口数 + 1；向量不足时 guest 驱动会退回 2 个 |
| `virtio-gpu-pci` | transport 为 `virtio-gpu*` 或 `VirtioGpuNativeSync` | 待实测 |
| 鼠标或触屏、键盘等输入设备 | `VirtioInput` | 待实测 |
| `virtio-wifi-pci` | `VirtioWifi` | 待实测 |
| `virtio-vsock-pci` | `VirtioVsockPipe` | 待实测 |
| `virtio-snd-pci` | `VirtioSndCard` | 待实测 |
| `goldfish_address_space` | 无条件，PCI 插槽 11 | 使用 INTx，无 MSI |

`virt` 在 macOS 上默认创建 **GICv2 + GICv2m**，v2m 声明 64 个 MSI SPI（`spi_index` 64–127）。Gunyah 提供的是 GICv3，且 doorbell 总数只有 32，所以 guest DTB 和 v2m 的数量都必须改。

## 预算估算（待实测参数行确认）

| 方案 | 估算 | 是否 `<= 32` |
| --- | --- | --- |
| 固定 13 + 约 7 个 virtio-mmio，PCI 全走共享 INTx | 约 20 | 是 |
| 在上一方案之上，PCI 全用 MSI | 约 40 | **否** |
| 去掉不用的固定中断，只给高负载 PCI 设备 MSI，其余走 INTx | 取决于取舍 | 可控制在 32 内 |

结论：**32 个 doorbell 在数量上可行，但不能照搬默认拓扑**。可靠性仍取决于下面的触发方式验证。

## Level-to-edge 方案（推断，M1B 验证）

`virtio-mmio` 和 MSI 本身是边沿语义。其余 level 设备由 QEMU 在用户态模拟，guest 对它们的 ACK 必然产生一次 MMIO 退出，因此可以：

1. 线路由低变高时 ring 一次；
2. guest 的 MMIO 访问处理完后，如果线路仍为高，再 ring 一次。

第 2 步只在设备确实还有未处理事件时触发。是否会丢中断或形成风暴，要在 M1B 用诊断 payload 压测，共享 INTx 是重点。

## 汇总检查（M0 门禁）

- 固定 SPI 数：13（源码核实）
- 目标 AVD 实际设备清单：待实测参数行
- 需分配 doorbell 的唯一 SPI 数：待定，必须 `<= 32`
- 空 `virtio-mmio` 槽位：不分配 doorbell，保留 MMIO 和 DT 节点
