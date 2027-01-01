# 实测证据（M0 / M1A / M1B / M1C，2027-01-01）

设备：SM8750 平板，macOS 27.3.1，`onepluspad-2pro-macos` 1.2.0，SIP 开启，普通用户。除 M1C 外，每台 VM 64 MiB RAM。测试程序与用法见 [`tests/gunyah/`](../../tests/gunyah/README.md)。日志里的用户目录、临时目录和局域网地址已替换。

| 文件 | 内容 |
| --- | --- |
| `m0-qemu-argv.log` | 官方模拟器（无窗口、无快照、克隆的 AVD）传给 QEMU 的参数；随后在 HVF 初始化处崩溃 |
| `m0-entitlement.log` | 签名对照，以及 `Stop` |
| `m1a-diag.log` | 入口寄存器、各宽度 MMIO、共享 RAM，1 / 5 / 50 台 VM |
| `m1b-kick.log` | 单 vCPU，单次信号 |
| `m1b-race.log` | 信号落在进入 `Run` 前后的竞态 |
| `m1b-race-v1-handler-flaw.log` | **作废**：对照组也启用了“移出入口”，只留作记录 |
| `m1b-pause.log` | 2 / 4 / 8 vCPU 的 pause_all / resume_all |
| `m1b-irq.log` | doorbell 百万次、屏蔽与 ISR 窗口、共享电平线重敲、32/33 个 doorbell、改亲和性、未取走的应答、PSCI 退出码 |
| `m1b-crash.log` | 带回写的 MMIO 读：该 vCPU 的 Run 返回 `0xe00002c7`，其他 vCPU 要靠 `Stop` 才退出 |
| `m1c-linux.log` | 官方 `kernel-ranchu` 启动到用户态：1 / 2 / 8 vCPU（1 GiB，完整控制台）、4 vCPU（2 GiB）；4 GiB 两次分配失败 |
| `m1c-repeat.log` | 1 / 2 / 4 / 8 vCPU，关机（smc）与重启（hvc）各 10 次，每次都校验磁盘哈希；512 MiB |
| `m1c-memory.log` | 只分配、不启动。重启前 104 次全部失败；重启后 69 分钟内 29 次全部成功（含 3 次 4 GiB） |
| `m1c-graphics.log` | 目标镜像里的图形组件，只读解析 |
| `m2a-c.log` | C 库 `src/gunyah`：官方内核启动 31 次，race 5 万次，8 vCPU pause 1000 次，15 个地址的设备访问 |
| `m2b-qemu.log` | 带 Gunyah 后端的 QEMU，`-fuchsia` 直接启动。`NOTE` 行说明用的是哪个程序：最初是 526156d，后来是改过一条指令的临时副本，再后来是正式包 cb1b376 和 f841d33 |
| `m2b-avd.log` | 官方 API 37 AVD（无窗口，2 GiB，4 核，软件渲染）启动到桌面，由 `tests/gunyah/avd.py` 记录。`NOTE` 行说明用的是哪个程序 |
| `m1-kernel-summary.log` | 整个测试期间驱动的全部内核消息 |

读日志时注意：

- `m0-entitlement.log` 里有一次 `state 7` 失败。原因是测试 guest 用带回写的 `str` 访问 GIC；去掉回写后不再出现。这说明 **guest 对 GIC 的这类访问会让 vCPU 以错误结束**（由修复结果推断，状态 7 的官方定义未查到）。
- `m1b-kick.log` 开头两次各 20 次的试跑，每轮循环次数是后来的 16 倍。
- `m1b-pause.log` 有三次显示 `0 machines`：当时内核日志还查不到。事后重查整个时间段，共 93 台 VM，与运行次数一致，没有遗漏，见 `m1-kernel-summary.log`。
- 每次运行前后的空闲内存受其他程序影响，单次差值不能说明问题。
- `m1b-irq.log` 里第一次 `windows 10000` 失败（“3 interrupts for two rings”）是测试的统计窗口太短，上一轮迟到的中断算进了下一轮。静默判定由 10 µs 加长到 300 µs 后重跑通过，并核对了累计中断数不超过敲击数。
- `m1b-crash.log` 的 `STOP` 是预期结果：这条命令专门触发 `state 7`。
- 每台 VM 有两条内核消息，所以 `kernel: 2 machines` 是一台 VM。
- `m1c-linux.log` 的第二次运行故意把设备树里的 doorbell 中断声明为电平（QEMU 对 PL011 和 PCI INTx 就是这样声明的）：21–24 次磁盘请求引起 100001 次中断，内核报 `nobody cared` 并关闭该中断，之后靠轮询读完。声明为边沿时是 14 次。
- `m1c-linux.log` 的 PL011 在 INTID 93，不在 QEMU 的 33：crate 只接受一段连续的 doorbell 编号，而磁盘在 94。
- 出现 `memory: 3 after N of M MiB` 时 VM 还没有建立：驱动找不到连续的 64 KiB 物理内存，这取决于当时的碎片。失败后内核标签 `VM_KERN_MEMORY_HV` 的当前值为 0，内存已归还。`m1c-repeat.log` 里这类失败单独计数，等 20 秒重试，不算启动失败。
- `m1c-graphics.log` 中 `vendor` 的内容出现两遍：一份来自 `vendor.img`，一份来自 `system.img` 里的动态分区。
- `m1c-memory.log`：1024–4096 MiB 各 10 次、重试 30 次、对照 14 次，没有一次成功，都停在 28–566 MiB，与申请大小和空闲量无关（空闲约 2.5 GiB 时也一样）。同一次开机的 17:19–17:22，1 GiB 和 2 GiB 曾经成功，所以能否分配取决于当时的内存状态。是不是之前的测试（尤其是两次 4 GiB）加重了碎片，没有验证。
- 内核实际用 4 KiB 页，只是对程序报告 16 KiB。因此一个 64 KiB 块要连续凑齐 16 个可搬移的页。
- 重启后（18:23:34 开机）：2 GiB 10/10、4 GiB 3/3、2.5 GiB 5/5、再测 2 GiB 5/5。2 GiB 的块数从 793 升到 4471，4 GiB 之后是 10835–11787：碎片在增加，但还没有造成失败。4 GiB 测试时用户的程序也在启动，不能把增加全归给它。
- `m2a-c.log` 里 `vcpu high 0x800000000` 第一次显示 FAILED：程序当时只接受“正常退出”，而客户机收到了外部中止。改为把两种结果都记下来后重测，结果相同。
- `m2a-c.log` 的启动测试用 QEMU `virt` 的 GIC 地址，doorbell 为 33、35–38、52、69、86、91、94。
- 镜像的 `virtio_pci.ko`（反汇编）：MSI-X 三次尝试都失败后，若 `pci_dev->irq` 不为 0，就以共享方式申请 INTx。没有用真实的 PCI 设备模型测过。
- 重启后第 18–69 分钟，每 10 分钟一次 2 GiB，6/6 成功；块数 15651、14825、20222、21642、21970、16040，空闲约 3 GiB，没有换出。期间另有约 50 台测试 VM。这段时间平板的负载较轻（匿名内存稳定在约 6.3 GiB），不能代表重度使用。
