# erhai-emulator，预览版 / preview

在一加平板 2 Pro 的 macOS 上，让 Android Studio 官方模拟器用 Gunyah 硬件加速。英文说明在后半部分。

**这是预览版。** 只在一台平板上测过，请不要用来存放重要数据。

## 需要什么

- 一加平板 2 Pro（SM8750），`onepluspad-2pro-macos` 1.2.0 或更高版本
- 官方 Android Emulator **37.3.10（BuildId 16970787）**，用 Android Studio 的 SDK Manager 安装
- arm64 系统镜像。测过的是 API 37 Google Play（`system-images;android-37.0;google_apis_playstore;arm64-v8a`）

## 安装

```sh
tar -xf erhai-emulator-*.tar.xz
cd erhai-emulator-*/
bash install.sh                 # SDK 不在 ~/Library/Android/sdk 时：bash install.sh SDK路径
```

脚本把官方模拟器复制到 `~/Library/Android/erhai-emulator/`，在副本上覆盖和签名。不需要 root，也不改官方模拟器。

**版本不符**：SDK 里已是更新的模拟器时，下载 [37.3.10](https://dl.google.com/android/repository/emulator-darwin_aarch64-16970787.zip) 解压到别处，再运行 `ERHAI_OFFICIAL=解压出的emulator目录 bash install.sh`。

## 使用

建议为它单独建一个 AVD：API 37、**RAM 2048 MB**、图形选 Automatic。

```sh
~/Library/Android/erhai-emulator/erhai-emulator -list-avds
~/Library/Android/erhai-emulator/erhai-emulator -avd AVD名字
```

官方模拟器的参数都可以照用。启动后它是普通的 adb 设备，可以用 `adb install`。

## 卸载

```sh
~/Library/Android/erhai-emulator/uninstall.sh
```

AVD、SDK 和官方模拟器都会保留。

## 已知问题

- **开机约半小时后就可能启动失败，往往要重启平板。** 每次启动都要一次分到 2 GB 的大块连续内存，macOS 用一段时间后会分不出来，即使空闲内存充足、只启动过两三次安卓。最快一次在开机 36 分钟后，当时空闲约 2.6 GB。这时会报 `gunyah: no contiguous memory`，重试 3 次后退出。可以先试在启动命令后加 `-memory 1536`：试过两次，成功一次，代价是后台应用更常被系统关掉。仍不行就重启平板，并在开机后尽早启动模拟器。先腾出内存没有用。见 [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339)。
- **Android Studio 的 Run / Debug 按钮还没有试过。** Studio 里启动 AVD 用的仍是官方模拟器，不是这个版本。命令行的 adb、APK 安装和 jdb 断点调试已验证。
- 没有快照，每次都是冷启动。在安卓里选“重启”会退出模拟器。
- 客户机里没有 Vulkan，图形是 GLES 3.1（API 35 以上）。
- 早期测试里 18 次关机有 2 次卡住不退出，之后没有再出现，原因没查明。
- 麦克风没有测过。崩溃报告默认只留在本机，不上传给 Google。
- 最多 8 个 vCPU。2 GB 内存偏紧，刚启动时系统会清掉一些后台进程。

---

# English

Runs Android Studio's official emulator with Gunyah hardware acceleration on macOS on the OnePlus Pad 2 Pro.

**This is a preview**, tested on a single tablet. Don't keep anything important in it.

**Needs:** OnePlus Pad 2 Pro (SM8750) with `onepluspad-2pro-macos` 1.2.0 or later; the official Android Emulator **37.3.10 (BuildId 16970787)** from the SDK Manager; an arm64 system image (tested: API 37 Google Play).

**Install:** unpack, then `bash install.sh [SDK]`. It copies the official emulator to `~/Library/Android/erhai-emulator/`, and patches and signs the copy. No root; the official emulator isn't changed. If your SDK already has a newer emulator, unpack [37.3.10](https://dl.google.com/android/repository/emulator-darwin_aarch64-16970787.zip) elsewhere and run `ERHAI_OFFICIAL=/path/to/emulator bash install.sh`.

**Use:** make a separate AVD with API 37, **2048 MB of RAM** and Automatic graphics, then `~/Library/Android/erhai-emulator/erhai-emulator -avd NAME`. The official emulator's options work.

**Remove:** `~/Library/Android/erhai-emulator/uninstall.sh`. AVDs and the SDK stay.

**Known issues**

- **Starting can fail from about half an hour after a boot, and often needs a restart of the tablet.** Each start needs 2 GB of memory in large contiguous pieces. After a while macOS can't provide them, even with plenty of memory free and after only two or three Android starts. The earliest failure was 36 minutes after a boot, with about 2.6 GB free. The emulator prints `gunyah: no contiguous memory` and exits after three retries. You can first try adding `-memory 1536` to the command: it worked in one of two tries, and Android then closes background apps more often. If that fails too, restart the tablet and start the emulator soon after. Freeing memory doesn't help. See [onepluspad-2pro-macos #1339](https://github.com/yzddmr6/onepluspad-2pro-macos/issues/1339).
- **Android Studio's Run and Debug buttons are untested**, and Studio's own Device Manager still starts the official emulator. adb, APK installs and breakpoints with jdb were tested from the command line.
- No snapshots; every start is a cold boot. Restarting Android ends the emulator.
- No Vulkan in the guest. Graphics are GLES 3.1 (API 35 and later).
- In early tests 2 of 18 shutdowns hung. It hasn't happened since, and we don't know why it did.
- The microphone is untested. Crash reports stay on your machine unless you ask for uploads.
- At most 8 vCPUs. 2 GB is tight: Android drops some background processes after a start.

Sources and licenses: `SOURCES.md`.
