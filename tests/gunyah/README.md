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

## 带 Gunyah 后端的 QEMU

`qemu.sh` 安装，`qemu.py` 测试。QEMU 由 `-fuchsia` 模式直接启动，不需要 AVD，也不经过 `emulator` 启动器。官方模拟器只读，所有改动都在仓库旁边的副本 `emulator-gunyah/` 里。

```sh
# 准备（内核、模块、磁盘、init）。target/ 已经有这些文件时跳过
MACOS_REPO=/path/to/onepluspad-2pro-macos ./build.sh
./prepare.py ~/Library/Android/sdk/system-images/android-37.0/google_apis_playstore/arm64-v8a target/linux-files

# 安装：核对 SHA-256、复制官方模拟器、覆盖、重新签名、检查动态库。可以一次给多个包；包里有 emulator 启动器时一并安装；已有的副本会改名保留
./qemu.sh ../../../emulator-gunyah ../../../incoming/PACKAGE SHA256 [PACKAGE2 SHA256]
./qemu.sh add ../../../emulator-gunyah ../../../incoming/PACKAGE SHA256    # 只把小包叠加到已有的副本上

# A 到 G，按顺序做，失败就停下来查
./run.sh m2b-qemu.log ./qemu.py version        # A 不带加速器，能加载、能显示版本
./run.sh m2b-qemu.log ./qemu.py boot           # B 1 vCPU，到 init，核对磁盘，关机
./run.sh m2b-qemu.log ./qemu.py smp            # C 4、8 vCPU 各关机 5 次，再各重启 1 次
./run.sh m2b-qemu.log ./qemu.py stress         # D virtio-mmio 可写磁盘 + 网络
./run.sh m2b-qemu.log ./qemu.py pci            # E 两个 virtio-blk-pci 和一个 virtio-net-pci 共用一条 INTx
./run.sh m2b-qemu.log ./qemu.py pause          # F 8 vCPU，负载下 stop/cont 1000 次
./run.sh m2b-qemu.log ./qemu.py errors         # G doorbell 超限、9 vCPU、-mem-path、savevm、system_reset
```

`run.sh` 以 3 退出，或者 `qemu.py` 报 `FAIL`，都不要继续。每项都有时限；完整日志在 `target/qemu/<名字>/`（`qemu.log`、`serial.log`），其中有本机路径，不进仓库。

加 `--accel tcg` 就用软件模拟跑同一套测试，官方程序也能跑：用来检查测试本身，也作对照。官方 37.3.10 上 `version`、`boot`、`stress`、`pci`、`pause` 都已通过；`errors` 和 `smp` 里的重启只对 Gunyah 有意义。

- `-feature -Vulkan` 不能少：自己编译的版本（不论加速器）在 `-fuchsia` 模式下初始化 gfxstream 的 Vulkan 时中止，报 `Failed to find memory type for ColorBuffers`；官方程序没有这个问题。根因待查。
- 参数里不能有 `-qemu`：`-fuchsia` 模式把它原样传给 QEMU，QEMU 报 `invalid option`。
- 无窗口版正常关机和参数错误时，进程都由 SIGUSR1 结束（rc -30），官方程序也一样，所以退出码不能说明成败，要看客户机和 QEMU 的输出。
- 动态库靠 `DYLD_LIBRARY_PATH`（`lib64`、`lib64/qt/lib`、`lib64/gles_angle`、`lib64/vulkan`）。少了 `gles_angle`，启动会停在加载 `libGLESv2.dylib`。
- 重新签名不开 hardened runtime，只留 `com.apple.security.hypervisor`。官方程序这样重签后，软件模拟仍能启动到关机。

### 官方 AVD

`avd.py` 在仓库旁边的 `avd/` 里建一个独立的 AVD，adb 用自己的端口和密钥，不碰用户的 AVD、adb 服务和 SDK。它记录启动到达的每一步，结束时正常关机，并检查有没有残留进程。

```sh
./app/build.sh                                       # 测试应用 target/check.apk，用 SDK 自带的工具编译
./run.sh m2b-avd.log ./avd.py NAME --check --secs 120    # 启动、装应用、instrumentation、滑动、关机
./run.sh m2b-avd.log ./avd.py NAME --check --use 30 --secs 300
```

在任何 Apple 芯片的 Mac 上作对照（官方模拟器加 HVF，其他参数相同；需要 SDK 里的同一个系统镜像、build-tools 和 platform，`avd/` 建在仓库旁边）：

```sh
./app/build.sh
./avd.py hvf30 --accel hvf --check --use 30 --secs 300             # 不停切换应用
./avd.py hvf-slow --accel hvf --check --use 10 --pace 30 --secs 300    # 每分钟两个应用
./avd.py hvf-idle --accel hvf --check --use 10 --pace -1 --secs 300    # 空闲
```

`avd/NAME.memory` 每 15 秒记一行模拟器和宿主的内存，每 5 分钟附一份 `vmmap -summary`。完整日志在 `avd/NAME.log`，其中有本机路径和局域网地址，不进仓库。

### 后端审阅（526156d）

读过源码、认为没有问题的：启动前的中断由 `gunyah_start` 补发；先清 `exit_request` 再清 `thread_kicked`，中间被忽略的 kick 所带的请求随后会被检查到；持有 BQL 时停机不会死锁，因为驱动的 Stop 只等还在 trap 里的线程，并主动唤醒它们；停机后其他 vCPU 停在 `halt_cond`；`virtio-mmio` 每个设备只有一条子总线，扫描时 `-device` 已经接好。这些都还要靠上面的测试证实。

待查：

- `GUNYAH_EXIT_NONE` 时总是取一次 BQL。vCPU 被抢占也会这样返回，8 vCPU 满载时可能争锁。可以在 `exit_request` 为 0 时直接继续运行，先测再改。
- 暂停时客户机的虚拟计时器不停，长时间暂停后客户机会看到时间跳变。
- 渲染器启动后，QEMU 里的 `exit(1)` 会卡住：它在主循环线程上析构渲染器，而 EGL 的工作线程不再返回。官方程序也这样（`-kernel` 指向不存在的文件，12 秒后仍不退出）。后端自己的错误因此改用 `_exit`；QEMU 其他地方的错误仍会卡住，没有处理。
- `savevm` 依靠 migration blocker 拒绝；模拟器自己的快照入口没有读过。

## 说明

`run.sh` 把输出追加到 `docs/evidence/LOG`，并在驱动报告异常时以 3 退出，此时不要继续。命令的含义见 `src/main.rs`（`signed`）、`src/bin/irq.rs`（`irq`）和 `src/bin/linux.rs`（`linux`）开头。`irq` 的 guest 在 `guest/`，用 Android NDK 的 clang 与 lld 编译，开启 MMU 和缓存。

`src/guest.s` 里的 `enter` 是不改驱动就能消除信号丢失的入口：检查标志与 `svc` 在同一段代码里，信号处理函数发现线程停在这一段时，把 PC 移到出口。QEMU 后端可以照搬这个做法。

`stop`、`kick`、`pause` 依赖 `Machine` 只有连接号这一个字段，编译时会检查大小；crate 改了结构就需要跟着改。

`prepare.py` 和 `image.py` 只读系统镜像。取出的内核与模块放在 `target/`，不进仓库。`cpio.py` 打包 initrd。
