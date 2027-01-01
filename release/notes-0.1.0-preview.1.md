在一加平板 2 Pro 的 macOS 上，让 Android Studio 官方模拟器用 Gunyah 硬件加速。**这是预览版**，只在一台平板上测过。

**需要**：一加平板 2 Pro（SM8750）、`onepluspad-2pro-macos` 1.2.0 或更高版本、官方 Android Emulator **37.3.10（BuildId 16970787）**、arm64 系统镜像（测过 API 37 Google Play）。

下载 `erhai-emulator-0.1.0-preview.1.tar.xz`，然后：

```sh
tar -xf erhai-emulator-0.1.0-preview.1.tar.xz
cd erhai-emulator-0.1.0-preview.1
bash install.sh
~/Library/Android/erhai-emulator/erhai-emulator -avd AVD名字
```

脚本把你自己的官方模拟器复制一份再打补丁，不需要 root，不改原版。建议单独建一个 AVD：API 37、RAM 2048 MB。卸载：`~/Library/Android/erhai-emulator/uninstall.sh`。

### 已知问题

- **可能分不到内存而启动失败，开着 Android Studio 时也遇到过。** 每次启动都要一次分到 2 GB 的大块连续内存。最快一次失败在开机 37 分钟后，之前只启动过 8 次安卓；当时开着 Android Studio，空闲内存只有约 212 MB。原因没有查清，也没有对照测试证实与 Studio 有关。失败时会报 `gunyah: no contiguous memory`，重试 3 次后退出。已知有效的办法是重启平板；试过先腾出约 2.3 GB 空闲内存，没有用。先启动模拟器再开 Studio 也许有用，还没有验证。见 [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339)。
- **Android Studio 的 Run / Debug 按钮还没有试过**，Studio 自己启动的仍是官方模拟器。命令行的 adb、APK 安装和 jdb 断点调试已验证。
- 没有快照，每次都是冷启动；客户机没有 Vulkan，图形是 GLES 3.1。
- 早期测试里 18 次关机有 2 次卡住，之后没有再出现。麦克风没有测过。

---

**Preview** of Gunyah hardware acceleration for Android Studio's official emulator on macOS on the OnePlus Pad 2 Pro, tested on one tablet. Needs `onepluspad-2pro-macos` 1.2.0 or later and the official emulator 37.3.10 (BuildId 16970787). Unpack, run `bash install.sh`, then `~/Library/Android/erhai-emulator/erhai-emulator -avd NAME`. It patches a copy; the official emulator isn't changed, and no root is needed. Main known issues: it may fail to start because macOS can't give it 2 GB of contiguous memory (the earliest failure was 37 minutes after a boot, with Android Studio open; restarting the tablet helps), and Android Studio's Run / Debug buttons are untested. The English guide is in the package's `README.md`.

---

`…-sources.tar`（482 MB）是 GPL 要求的对应源码，使用时不用下载。许可见包内 `SOURCES.md`。Corresponding source, as the GPL asks; not needed to use the emulator.

本项目与 Google、高通、一加无关。Not affiliated with Google, Qualcomm or OnePlus.
