# Gunyah 测试程序

直接用参考仓库的 Rust crate `gunyah` 建 VM，不改驱动，也不改参考仓库。每条命令都有看门狗。

```sh
MACOS_REPO=/path/to/onepluspad-2pro-macos ./build.sh
./run.sh LOG signed stop
./run.sh LOG signed diag 50
./run.sh LOG signed kick wfi 5000
./run.sh LOG signed race atomic 50000 3000 5000
./run.sh LOG signed pause 8 mixed atomic 1000
./run.sh LOG irq storm 1000000 64 500 1
./run.sh LOG irq level fall 1000000 4 1

./prepare.py ~/Library/Android/sdk/system-images/android-37.0/google_apis_playstore/arm64-v8a target/linux-files
./run.sh LOG linux target/linux-files 1024 8 smc poweroff full disk
./repeat.sh LOG 10 512 "1 2 4 8"

./memory.py ../../docs/evidence/LOG sweep 10
```

C 库 `src/gunyah` 的测试在 `c/`，不经过 Rust crate：

```sh
./c/files.py target/linux-files 512
./run.sh LOG boot target/linux-files 512 8 poweroff full
./run.sh LOG vcpu race 50000 3000 5000
./run.sh LOG vcpu pause 8 1000
./run.sh LOG vcpu high 0x800000000
```

`run.sh` 把输出追加到 `docs/evidence/LOG`，并在驱动报告异常时以 3 退出，此时不要继续。命令的含义见 `src/main.rs`（`signed`）、`src/bin/irq.rs`（`irq`）和 `src/bin/linux.rs`（`linux`）开头。`irq` 的 guest 在 `guest/`，用 Android NDK 的 clang 与 lld 编译，开启 MMU 和缓存。

`src/guest.s` 里的 `enter` 是不改驱动就能消除信号丢失的入口：检查标志与 `svc` 在同一段代码里，信号处理函数发现线程停在这一段时，把 PC 移到出口。QEMU 后端可以照搬这个做法。

`stop`、`kick`、`pause` 依赖 `Machine` 只有连接号这一个字段，编译时会检查大小；crate 改了结构就需要跟着改。

`prepare.py` 和 `image.py` 只读系统镜像。取出的内核与模块放在 `target/`，不进仓库。
