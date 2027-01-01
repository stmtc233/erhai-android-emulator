# 设备与中断矩阵（Device & IRQ Matrix）

> **用途**：记录锁定版本（`37.3.10 / BuildId 16970787`）的真实设备拓扑、SPI 编号与触发类型，防止超过 `Sm8750Gunyah` 的 **32 个 doorbell 上限**，并指导逐设备的 level-to-edge 审计。
>
> **依据**：地址与编号来自 `external/qemu` 提交 `112a5c5e7954e4d34831d853476da67f35bc2967`；设备清单来自平板上官方模拟器的真实参数行（[`m0-qemu-argv.log`](evidence/m0-qemu-argv.log)，无窗口、无快照、关音频；带窗口时可能不同）。

## 更正：实际主板是 `virt`，不是 `ranchu`

Apple arm64 宿主上，launcher 传入 `-machine type=virt`（`android-qemu2-glue/main.cpp:2699`，真实参数行已确认）。`type=ranchu`（`main.cpp:2719`）只用于非 arm64 宿主。因此应审计和修改 **`hw/arm/virt.c`**，`hw/arm/ranchu.c` 的地址与中断表不适用。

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
- 目标 AVD 实际占用 **7** 个：5 个 `virtio-blk-device`（vendor、encrypt、userdata、cache、system）、`virtio-net-device`、`virtio-rng-device`。
- 目标镜像写死了 `a003c00.virtio_mmio`（槽位 30，fstab）和 `a003600.virtio_mmio`（槽位 27，启动参数）。**MMIO 地址不能挪动，空槽也不能靠压缩编号去掉**；只需不为空槽分配 doorbell。

## `virtio-pci` 与 MSI

arm64 下并非所有设备都走 `virtio-mmio`。目标 AVD 的参数行里有 **17** 个 `virtio-pci` 设备，另有 `virt` 自带的 `goldfish_address_space`：

| 设备 | 条件 | 数量 |
| --- | --- | ---: |
| `virtio-serial` | `VirtconsoleLogcat`、`ModemSimulator` | 2 |
| `virtio_input_multi_touch_pci_1..11` | `VirtioInput` | 11 |
| `virtio-keyboard-pci` | `VirtioInput` | 1 |
| `virtio-wifi-pci` | `VirtioWifi` | 1 |
| `virtio-vsock-pci` | `VirtioVsockPipe` | 1 |
| `virtio-snd-pci` | `VirtioSndCard` | 1 |
| `virtio-gpu-pci` | transport 为 `virtio-gpu*` 或 `VirtioGpuNativeSync` | 0（当前配置未启用） |
| `goldfish_address_space` | 无条件，PCI 插槽 11；Gunyah 下不创建 | 1，使用 INTx，无 MSI |

每个 virtio-pci 设备启用 MSI-X 时至少要 2 个向量，或由 guest 驱动退回 INTx。内核的 `ARM_GIC_V2M`、`ARM_GIC_V3`、`PCI_MSI` 均已启用。

`virt` 在 macOS 上默认创建 **GICv2 + GICv2m**，v2m 声明 64 个 MSI SPI（`spi_index` 64–127）。Gunyah 提供的是 GICv3，且 doorbell 总数只有 32，所以 guest DTB 和 v2m 的数量都必须改。

## 预算（按真实参数行）

| 方案 | 估算 | 是否 `<= 32` |
| --- | --- | --- |
| 固定 13 + 7 个 virtio-mmio，PCI 全走共享 INTx | 20 | 是 |
| 在上一方案之上，17 个 PCI 设备各用 MSI-X | 至少 54 | **否** |
| 去掉不用的固定中断，只给高负载 PCI 设备 MSI，其余走 INTx | 取决于取舍 | 可控制在 32 内 |

结论：**32 个 doorbell 在数量上可行，但不能照搬默认拓扑**。可靠性仍取决于下面的触发方式验证。

## Level-to-edge 方案（M1B 已验证）

`virtio-mmio` 和 MSI 本身是边沿语义。其余 level 设备由 QEMU 在用户态模拟，规则如下：

1. 线路由低变高时 ring 一次；
2. **共享线上任何一个源撤销后（guest ACK 或设备自行撤销），只要线路仍为高，就再 ring 一次。**

平板实测，4 条共享线各挂 4 个设备，每组 100 万事件（[`m1b-irq.log`](evidence/m1b-irq.log)）：

| 补发规则 | vCPU | 设备自行撤销 | 卡住次数 | 空中断 |
| --- | ---: | --- | ---: | ---: |
| 不补发（对照） | 1 / 4 | 否 | 800 | 不足 1% |
| 只在 ACK 后补发 | 1 / 4 | 否 | 0 | 12.4% / 9.1% |
| 只在 ACK 后补发 | 4 | 是 | **120** | 12.5% |
| **任何撤销后补发（采用）** | 1 / 4 | 是 | 0 | 15.6% / 13.9% |
| 每次 MMIO 访问后补发 | 4 | 是 | 0 | 15.4%，ring 次数多约 85% |

所有组都没有中断风暴。这里用的是诊断 payload，真实 guest 驱动的 ACK 行为仍要在 M2A 验证。

**Guest DTB 要求**：上表中标为 Level 的设备，在 Gunyah 后端生成的 guest DTB 里都要改为 `EDGE_LO_HI`。M1C 实测，声明为 level 会引发中断风暴（见 DESIGN 1.4）。

## 汇总检查（M0 门禁）

- 固定 SPI 数：13（源码核实）
- 目标 AVD 设备：7 个 virtio-mmio，17 个 virtio-pci（已实测）
- 需分配 doorbell 的唯一 SPI 数：INTx 方案为 20；共享线与 32 个 doorbell 的可靠性已由 M1B 诊断 payload 验证
- 空 `virtio-mmio` 槽位：不分配 doorbell，保留 MMIO 和 DT 节点
