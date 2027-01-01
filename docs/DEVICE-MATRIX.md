# 设备与中断矩阵（Device & IRQ Matrix）

> **用途**：在 M0 阶段核实锁定版本（`37.3.10 / BuildId 16970787`）`hw/arm/ranchu.c` 与目标 AVD 的真实设备拓扑、SPI 编号与中断触发类型，防止超过 `Sm8750Gunyah` 的 **32 个 doorbell 上限**，并指导逐设备的 level-to-edge 审计。

## 编号约定（避免 double-offset）

- **`spi_index`**：DT interrupt specifier 中的 SPI 序号（从 `0` 开始）。
- **`gic_intid`**：GIC 中断号，`gic_intid = 32 + spi_index`。
- **`bell_label`**：RM DTB 中 `doorbell` 节点的 `label`，与 `gic_intid` 保持一致（支持稀疏集合）。

## 待核实设备清单（M0 填充）

| 设备 | 对应 `virtio-mmio` 槽位（空槽勿分配） | MMIO GPA | `spi_index` | `gic_intid` / `bell_label` | 触发类型 | Guest 驱动 | MVP 必需 | 备注 / 协议审计 |
| --- | --- | --- | ---: | ---: | --- | --- | --- | --- |
| PL011 UART | — | 待核实 | 待核实 | 待核实 | Level | `amba-pl011` | 诊断 | M1 优先 polling earlycon |
| RTC (PL031) | — | 待核实 | 待核实 | 待核实 | Level | `rtc-pl031` | 待核实 | MVP 评估禁用非必要中断 |
| `virtio-blk` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_blk` | 是 | 需验证高 QD 下 edge 通知无丢失 |
| `virtio-net` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_net` | 是 | 需验证持续收发无 hang |
| `virtio-console` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_console` | 待核实 | 核实 AVD 是否依赖 |
| `virtio-input` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_input` | M2C | 触控/键盘 |
| `virtio-vsock` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `vmw_vsock_virtio` | 待核实 | 核实 ADB 传输路径（pipe vs vsock） |
| `virtio-gpu` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_gpu` | M2C/M3 | 结合 M0 图形审计确认 |
| `virtio-rng` | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | `virtio_rng` | 待核实 | — |
| `goldfish-pipe` | — | 待核实 | 待核实 | 待核实 | 待核实 | `goldfish_pipe` | 待核实 | 核实目标镜像是否启用 |
| `goldfish-address-space` | — | 待核实 | 待核实 | 待核实 | 待核实 | `goldfish_address_space` | 待核实 | 与 M0 动态 GPA 映射审计联动 |
| 其他 Android/Ranchu 设备 | — | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | 待核实 | — |

## 汇总检查（M0 门禁）

- 已核实目标 AVD 静态绑定设备数：`<待填>`
- 需分配 doorbell 的唯一 SPI 数：`<待填>`（**必须 `<= 32`**）
- 预建但为空的 `virtio-mmio` transport 槽位数：`<待填>`（不为其分配 doorbell；同时核实禁用空槽是否影响块设备/PCI 枚举顺序）
