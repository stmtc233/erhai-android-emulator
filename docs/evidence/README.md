# 实测证据（M0 / M1A / M1B kick，2027-01-01）

设备：SM8750 平板，macOS 27.3.1，`onepluspad-2pro-macos` 1.2.0，SIP 开启，普通用户。每台 VM 64 MiB RAM。测试程序与用法见 [`tests/gunyah/`](../../tests/gunyah/README.md)。日志里的用户目录、临时目录和局域网地址已替换。

| 文件 | 内容 |
| --- | --- |
| `m0-qemu-argv.log` | 官方模拟器（无窗口、无快照、克隆的 AVD）传给 QEMU 的参数；随后在 HVF 初始化处崩溃 |
| `m0-entitlement.log` | 签名对照，以及 `Stop` |
| `m1a-diag.log` | 入口寄存器、各宽度 MMIO、共享 RAM，1 / 5 / 50 台 VM |
| `m1b-kick.log` | 单 vCPU，单次信号 |
| `m1b-race.log` | 信号落在进入 `Run` 前后的竞态 |
| `m1b-race-v1-handler-flaw.log` | **作废**：对照组也启用了“移出入口”，只留作记录 |
| `m1b-pause.log` | 2 / 4 / 8 vCPU 的 pause_all / resume_all |
| `m1-kernel-summary.log` | 整个测试期间驱动的全部内核消息 |

读日志时注意：

- `m0-entitlement.log` 里有一次 `state 7` 失败。原因是测试 guest 用带回写的 `str` 访问 GIC；去掉回写后不再出现。这说明 **guest 对 GIC 的这类访问会让 vCPU 以错误结束**（由修复结果推断，状态 7 的官方定义未查到）。
- `m1b-kick.log` 开头两次各 20 次的试跑，每轮循环次数是后来的 16 倍。
- `m1b-pause.log` 有三次显示 `0 machines`：当时内核日志还查不到。事后重查整个时间段，共 93 台 VM，与运行次数一致，没有遗漏，见 `m1-kernel-summary.log`。
- 每次运行前后的空闲内存受其他程序影响，单次差值不能说明问题。
