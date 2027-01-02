# 未修改模拟器 37.3.10（BuildId 16970787）的基线构建

在 Apple M6 / 16 GB 的 Mac mini（macOS 27.3.1）上实测，只构建 darwin-aarch64。

## 复现

```sh
baseline/fetch.sh SRC                                          # 需要 repo；约 60 GB
git -C SRC/external/qemu apply --unidiff-zero "$PWD/baseline/sdk-26.5.patch"
export DEVELOPER_DIR=/path/to/Xcode-26.5.app/Contents/Developer  # 不需要 sudo 或 xcode-select
baseline/build.sh SRC OUT                                      # 产物在 OUT/distribution/emulator
LAB=... baseline/boot.sh OUT/distribution/emulator LOGS        # LAB 内有 sdk/ avd/base.avd home/
baseline/compare.sh ~/Library/Android/sdk/emulator OUT/distribution/emulator
```

`package.sh` 把自行编译的文件打成小包，解压到官方目录的**副本**上使用。

## 在 GitHub 上编译

[`emulator.yml`](../.github/workflows/emulator.yml) 用公开仓库免费的 `macos-26` 机器（3 核、7 GB 内存）编译带 Gunyah 后端的版本。改动 `src/`、`patches/`、`scripts/`、`baseline/` 后推送就会自动开始，也可以在 Actions 页面手动运行。

- [`fetch-min.sh`](fetch-min.sh) 只下载编译会读到的部分，约 9 GB，5 分钟。整套源码约 60 GB。
- 第一次完整编译 57 分钟，全程 64 分钟。源码加产物约占 25 GB，机器上空闲 96 GB。有 ccache 缓存时编译 5 分半，全程 13 分钟（源码没有改动时实测）。
- 产物是 `gunyah-<提交>.tar.xz`，包含所有自行编译的程序和动态库，保留 14 天，登录 GitHub 才能下载。解压到官方目录的**副本**上使用。
- GitHub 的机器没有跑启动测试，能否进入桌面要在真机上验证：把包解压到官方副本，再运行 `EXTRA=-no-window baseline/boot.sh`。

与本机用同样源码编译的 3f9d580 相比，18 个文件的导入符号、导出符号和 `otool -L` 都没有差别，无窗口主程序的 `__text` 大小也相同；差别在字符串区，与源码路径长度不同相符。GitHub 的包在 Mac mini 上用 HVF 23 秒进入 Launcher，退出码 0。

## 版本如何确定

[`pins.tsv`](pins.tsv) 列出 63 个仓库的 SHA 和依据，[`emulator-37.3.10-16970787.xml`](emulator-37.3.10-16970787.xml) 是对应的 manifest。

| 依据 | 数量 | 含义 | 性质 |
| --- | --- | --- | --- |
| `snap-16970787` | 1 | `external/qemu`，提交说明直接写明 BuildId | 已证实 |
| `mainline-snap-*` | 23 | 这次发布没有新快照，取 `emu-main-dev` 主线上当时最近的一次发布快照 | 推断 |
| `mainline-commit` | 5 | 主线上当时的提交，不是快照 | 推断 |
| `unchanged-tip` | 34 | 分支末端早于这次发布，之后没有变过 | 推断 |

时间点取 `external/qemu` 快照合入主线的时刻（2026-11-25 00:01:57 UTC）。沿第一父提交查找，避免选到当时还没合入的旁支提交。`external/qemu` 的 `source.properties` 是 37.3.10，与官方一致。

## 与官方构建的差异

- **macOS SDK**：官方用 13.3（Google 内部存储桶），这里用 Xcode 26.5 的 26.5。构建脚本的白名单没有 26.5，所以 [`sdk-26.5.patch`](sdk-26.5.patch) 加了一个版本号。这是唯一的改动，不涉及产品源码。
- **签名**：ad-hoc，没有 hardened runtime。官方是正式签名加 hardened runtime。entitlement 的键相同。
- 没有崩溃上报，没有跑单元测试。

## 结果

| 项目 | 结果 |
| --- | --- |
| 编译 | 10213 步，12 分 17 秒，无报错（期间还有另一项编译在跑） |
| 启动 API 37 AVD | HVF，24 秒 `boot_completed`（无窗口）；带窗口为 44 秒，当时机器在满载编译。两次都进入 Launcher、退出码 0。[截图](../docs/evidence/m0-baseline-home.png) |
| Qt | 两边都是 6.5.3，同一份预编译库 |
| 文件清单 | 没有缺文件。官方多 4 个 `._*`；`libprotobuf.dylib` 在这里是符号链接 |
| `otool -L` | `emulator` 和 `libandroid-emu-shared.dylib` 少直接链接 CoreServices，其余相同（忽略 SDK 带来的版本号） |
| `nm -u` | 每个文件相差 0 到 12 个符号，多数是 libc++ 的内联差异，另有 `_setbuf`、`_log2f`、`_frexpl`、`_wmemchr` |
| 增量编译 | 改 `target/arm/` 下一个文件后，重编并链接两个主程序约 1.3 秒；重编两个主程序的其余目标共 27 秒（625 步） |

启动参数是 `-gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle -no-snapshot`。完整对比见 [`m0-baseline-compare.log`](../docs/evidence/m0-baseline-compare.log)。
