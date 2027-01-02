# erhai-emulator，预览版 / preview

在一加平板 2 Pro 的 macOS 上，让 Android Studio 官方模拟器用 Gunyah 硬件加速。英文说明在后半部分。

**这是预览版。** 只在一台平板上测过，请不要用来存放重要数据。

## 需要什么

- 一加平板 2 Pro（SM8750），`onepluspad-2pro-macos` 1.2.0 或更高版本
- Android SDK（装 Android Studio 就有）。本包只适用于 `emulator.version` 里写的那个官方模拟器版本
- arm64 系统镜像。测过的是 API 37 Google Play（`system-images;android-37.0;google_apis_playstore;arm64-v8a`）

## 安装

一条命令，会自动选择和下载合适的版本：

```sh
curl -fsSL https://raw.githubusercontent.com/stmtc233/erhai-android-emulator/main/get.sh | bash
```

`… | bash -s -- --list` 列出支持的官方版本，`--emulator 37.3.10` 指定版本，`--sdk SDK路径` 指定 SDK。需要另外下载官方模拟器时，它会先请你阅读并接受 Google 的条款。再运行一次就是更新。

或者下载安装包后手动安装：

```sh
tar -xf erhai-emulator-*.tar.xz
cd erhai-emulator-*/
bash install.sh                 # SDK 不在 ~/Library/Android/sdk 时：bash install.sh SDK路径
```

脚本把官方模拟器复制到 `~/Library/Android/erhai-emulator/`，在副本上覆盖和签名。不需要 root，也不改官方模拟器。为了让 `erhai-emulator` 命令在任何目录可用，它会在 `~/.zshrc`（用 bash 时是 `~/.bash_profile` 或 `~/.profile`）里加一行 PATH，卸载时删掉。不想要的话，安装时设 `ERHAI_NO_PATH=1`。

**版本不符**：手动安装时，SDK 里的模拟器必须正好是本包对应的版本。不是的话，用上面的一条命令安装，或自行下载对应的官方版本（如 [37.3.10](https://dl.google.com/android/repository/emulator-darwin_aarch64-16970787.zip)）解压到别处，再运行 `ERHAI_OFFICIAL=解压出的emulator目录 bash install.sh`。

## 使用

建议为它单独建一个 AVD：API 37、**RAM 2048 MB**、图形选 Automatic。

```sh
erhai-emulator                  # 列出 AVD 供选择，回车是上次那个；只有一个就直接启动
erhai-emulator -avd AVD名字     # 直接指定
```

刚装好时要新开一个终端窗口；用 `ERHAI_NO_PATH=1` 装的，用完整路径 `~/Library/Android/erhai-emulator/erhai-emulator`。官方模拟器的参数都可以照用。启动后它是普通的 adb 设备，可以用 `adb install`。

## 卸载

```sh
~/Library/Android/erhai-emulator/uninstall.sh
```

AVD、SDK 和官方模拟器都会保留。

## 已知问题

- **开机约半小时后，启动经常失败。** 每次启动都要一次分到 2 GB 的大块连续内存，macOS 用一段时间后会分不出来，空闲内存充足时也会。实测一次开机后的 5 个多小时里，15 次启动成功 5 次，最早一次失败在开机 36 分钟后；拿到内存后安卓都能正常使用。失败时会报 `gunyah: no contiguous memory`，重试 3 次后退出。可以依次试：加 `-memory 1536` 再启动（9 次成功 4 次，后台应用会更常被系统关掉）；过一段时间再试，可能要两小时以上；重启平板，并在开机后尽早启动模拟器。先腾出内存没有用。见 [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339)。
- **Android Studio 里的启动按钮不能用。** Studio 启动的是官方模拟器，它在这台平板上一启动就崩溃。请用上面的命令启动。Run / Debug 按钮还没有试过；命令行的 adb、APK 安装和 jdb 断点调试已验证。
- 没有快照，每次都是冷启动。在安卓里选“重启”会退出模拟器。
- 客户机里没有 Vulkan，图形是 GLES 3.1（API 35 以上）。
- 早期测试里 18 次关机有 2 次卡住不退出，之后没有再出现，原因没查明。
- 麦克风没有测过。崩溃报告默认只留在本机，不上传给 Google。
- 最多 8 个 vCPU。2 GB 内存偏紧，刚启动时系统会清掉一些后台进程。

---

# English

Runs Android Studio's official emulator with Gunyah hardware acceleration on macOS on the OnePlus Pad 2 Pro.

**This is a preview**, tested on a single tablet. Don't keep anything important in it.

**Needs:** OnePlus Pad 2 Pro (SM8750) with `onepluspad-2pro-macos` 1.2.0 or later; the Android SDK (comes with Android Studio); an arm64 system image (tested: API 37 Google Play).

**Install** with one command, which picks and downloads the right version:

```sh
curl -fsSL https://raw.githubusercontent.com/stmtc233/erhai-android-emulator/main/get.sh | bash
```

`… | bash -s -- --list` lists the supported official versions; `--emulator 37.3.10` picks one; `--sdk DIR` says where the SDK is. If it has to download the official emulator, it first asks you to read and accept Google's terms. Run it again to update.

**By hand:** unpack a package, then `bash install.sh [SDK]`. It copies the official emulator to `~/Library/Android/erhai-emulator/`, and patches and signs the copy. No root; the official emulator isn't changed. So that `erhai-emulator` works in every folder, it adds one PATH line to `~/.zshrc` (with bash: `~/.bash_profile` or `~/.profile`), which the uninstaller removes; `ERHAI_NO_PATH=1` leaves it out. The SDK's emulator must be exactly the version in `emulator.version`; if it isn't, unpack that one (such as [37.3.10](https://dl.google.com/android/repository/emulator-darwin_aarch64-16970787.zip)) elsewhere and run `ERHAI_OFFICIAL=/path/to/emulator bash install.sh`.

**Use:** make a separate AVD with API 37, **2048 MB of RAM** and Automatic graphics, then run `erhai-emulator` in a new terminal window. It lists your AVDs, and Enter starts the last one; with a single AVD it starts that. `-avd NAME` and the official emulator's other options work.

**Remove:** `~/Library/Android/erhai-emulator/uninstall.sh`. AVDs and the SDK stay.

**Known issues**

- **From about half an hour after a boot, starting often fails.** Each start needs 2 GB of memory in large contiguous pieces. After a while macOS can't always provide them, even with plenty of memory free. In a test over more than 5 hours after one boot, 5 of 15 starts succeeded, and the earliest failure was 36 minutes after the boot. Once it had its memory, Android ran normally. On failure the emulator prints `gunyah: no contiguous memory` and exits after three retries. Things to try, in this order: add `-memory 1536` (4 of 9 tries succeeded; Android then closes background apps more often); try again later, which can take two hours or more; restart the tablet, and start the emulator soon after. Freeing memory doesn't help. See [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339).
- **Android Studio's own start button doesn't work.** It starts the official emulator, which crashes at once on this tablet; use the command above. The Run and Debug buttons are untested. adb, APK installs and breakpoints with jdb were tested from the command line.
- No snapshots; every start is a cold boot. Restarting Android ends the emulator.
- No Vulkan in the guest. Graphics are GLES 3.1 (API 35 and later).
- In early tests 2 of 18 shutdowns hung. It hasn't happened since, and we don't know why it did.
- The microphone is untested. Crash reports stay on your machine unless you ask for uploads.
- At most 8 vCPUs. 2 GB is tight: Android drops some background processes after a start.

Sources and licenses: `SOURCES.md`.
