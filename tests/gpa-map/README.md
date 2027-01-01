# GPA 映射观测

统计官方模拟器在启动与绘图期间调用 `hv_vm_map` / `hv_vm_unmap` / `hv_vm_protect` 的次数、GPA、大小和来源。只做观测：`hvtrace.c` 用 dyld interpose 记录后原样转发，不是 Hypervisor.framework 垫片。需要 HVF 可用的 Apple 芯片 Mac，不用 sudo，不关 SIP，不用重签名（官方 QEMU 自带 `allow-dyld-environment-variables` 和 `disable-library-validation`）。

`LAB` 是一个独立目录，里面放 `sdk/{emulator,platform-tools/adb,system-images,platforms}` 的副本和 `avd/NAME.{ini,avd/config.ini}`。**每次 `trace` 都会清空该 AVD 的数据**，不要指向自己在用的 AVD。

```sh
export LAB=/path/to/lab
./run.sh build
./run.sh trace base 5640
./run.sh trace base 5640 -gpu swiftshader
./run.sh trace soft 5650 -gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle
./run.sh trace base 5640 -gpu host -feature Minigbm,-Vulkan,-GuestAngle
python3 symbols.py "$LAB/sdk/emulator/qemu/darwin-aarch64/qemu-system-aarch64" < "$LAB"/logs/soft/hvtrace.qemu-system-aarch64.*.log
```

`run.sh` 依次启动、安装 `app/`（HWUI 文字、GLES 三角形、视频解码）、录屏并回放、旋转屏幕、打开 Chrome 与设置，最后关机，并在每一步打印累计的映射次数。
