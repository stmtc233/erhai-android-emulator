在一加平板 2 Pro 的 macOS 上，让 Android Studio 官方模拟器用 Gunyah 硬件加速。**这是预览版**，只在一台平板上测过。

**需要**：一加平板 2 Pro（SM8750）、`onepluspad-2pro-macos` 1.2.0 或更高版本、官方 Android Emulator **37.3.10（BuildId 16970787）**、arm64 系统镜像（测过 API 37 Google Play）。

下载 `erhai-emulator-0.1.0-preview.2-for-37.3.10.tar.xz`，然后：

```sh
tar -xf erhai-emulator-0.1.0-preview.2-for-37.3.10.tar.xz
cd erhai-emulator-0.1.0-preview.2-for-37.3.10
bash install.sh
```

新开一个终端窗口，运行 `erhai-emulator` 启动。

脚本把你自己的官方模拟器复制一份再打补丁，不需要 root，不改原版，只在 `~/.zshrc` 里加一行 PATH，卸载时删掉。建议单独建一个 AVD：API 37、RAM 2048 MB。卸载：`~/Library/Android/erhai-emulator/uninstall.sh`。

### 与预览版 1 相比

- 全部由 GitHub Actions 从标签对应的提交编译和打包。加速功能没有变化。
- 分不到内存时，报错会说明可以怎么做；包内 README 换成了最新的实测数据。
- 启动不用再输入路径和 AVD 名字：在任何目录运行 `erhai-emulator`，有多个 AVD 时列出来选，回车是上次那个。
- 卸载脚本会清理所有已安装的版本。

### 已知问题

- **开机约半小时后，启动经常失败。** 每次启动都要一次分到 2 GB 的大块连续内存，macOS 用一段时间后会分不出来，空闲内存充足时也会。实测一次开机后的 5 个多小时里，15 次启动成功 5 次，最早一次失败在开机 36 分钟后；拿到内存后安卓都能正常使用。失败时会报 `gunyah: no contiguous memory`，重试 3 次后退出。可以依次试：加 `-memory 1536` 再启动（9 次成功 4 次，后台应用会更常被系统关掉）；过一段时间再试，可能要两小时以上；重启平板，并在开机后尽早启动模拟器。先腾出内存没有用。见 [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339)。
- **Android Studio 里的启动按钮不能用。** Studio 启动的是官方模拟器，它在这台平板上一启动就崩溃。请用上面的命令启动。Run / Debug 按钮还没有试过；命令行的 adb、APK 安装和 jdb 断点调试已验证。
- 没有快照，每次都是冷启动；客户机没有 Vulkan，图形是 GLES 3.1。
- 早期测试里 18 次关机有 2 次卡住，之后没有再出现。麦克风没有测过。

---

**Preview** of Gunyah hardware acceleration for Android Studio's official emulator on macOS on the OnePlus Pad 2 Pro, tested on one tablet. Needs `onepluspad-2pro-macos` 1.2.0 or later and the official emulator 37.3.10 (BuildId 16970787). Unpack, run `bash install.sh`, then `erhai-emulator` in a new terminal window, which lets you choose the AVD. It patches a copy; the official emulator isn't changed, and no root is needed. Main known issues: from about half an hour after a boot, starting often fails because macOS can't give it 2 GB of contiguous memory, even with plenty free (try `-memory 1536`, wait, or restart the tablet); and Android Studio's own start button starts the official emulator, which crashes on this tablet, so use the command above. Studio's Run / Debug buttons are untested. New since preview 1: the `erhai-emulator` command works in every folder and asks which AVD to start, built and packed by GitHub Actions, a clearer message when memory can't be had, and an updated guide; the acceleration itself is the same. The English guide is in the package's `README.md`.

---

`…-sources.tar`（约 480 MB）是 GPL 要求的对应源码，使用时不用下载。许可见包内 `SOURCES.md`。Corresponding source, as the GPL asks; not needed to use the emulator.

本项目与 Google、高通、一加无关。Not affiliated with Google, Qualcomm or OnePlus.
