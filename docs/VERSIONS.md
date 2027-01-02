# 官方模拟器版本与分发

我们的补丁改的是 QEMU 源码，编译结果又要和官方包里的 Qt、ANGLE 等库一起用，所以**一个安装包只适用于一个官方版本**（BuildId 完全相同）。而 SDK Manager 只提供最新版，会把用户 SDK 里的模拟器升级走。

## 做法

- [`release/versions.tsv`](../release/versions.tsv) 列出支持的官方版本，每行一个：安装包、SHA-256、Google 官方下载地址和 SHA-1。第一行是默认版本。
- [`get.sh`](../get.sh) 读 `main` 分支上的这张表来选包：
  1. SDK 里的模拟器在表里，就用它，不用另外下载。
  2. 不在表里，就取第一行，从 Google 下载那个官方版本，单独放在 `~/Library/Android/erhai-emulator/official-版本-BuildId/`。下载前由安装的人自己接受 Google 的条款，脚本没有跳过这一步的选项。
  3. `--emulator 37.3.10` 可以指定版本。
- 程序文件来自安装包，`install.sh`、`uninstall.sh` 和启动脚本 `erhai-emulator` 用 `main` 上最新的，所以改这三个脚本不用重新发包，但要兼容表里所有的包。
- SDK 里只替换 `emulator/emulator` 一个文件（让 Android Studio 启动补丁版），原文件留作 `emulator.official`，卸载时还原；`ERHAI_NO_STUDIO=1` 不替换。SDK Manager 升级不影响已装好的补丁版，但会冲掉这个替换，要再运行一次安装。
- 各版本装在各自的目录里，`erhai-emulator` 命令启动最后安装的那个。要换回来，用 `--emulator` 再装一次，官方文件不会重复下载。

改了表并合并到 `main` 就对所有人生效，脚本和用户用的命令都不用变。

## 增加一个官方版本

1. 在 Google 的 [`repository2-3.xml`](https://dl.google.com/android/repository/repository2-3.xml) 里找到 `path="emulator"` 的新版本，记下 BuildId（在文件名里）、`darwin_aarch64` 的地址和 SHA-1。`channel-0` 是稳定版，其余是预览通道，一般只跟稳定版。
2. 确定对应的源码提交，更新 `baseline/`（`pins.tsv`、manifest、`build.sh` 里的 BuildId）、`scripts/apply.sh` 里的提交和 `release/SOURCES.md`，把补丁移植过去。方法见 [`baseline/README.md`](../baseline/README.md)。
3. 换掉 [`release/official/`](../release/official) 里的许可清单和版本号。
4. 按下面的步骤发版。包名形如 `erhai-emulator-0.2.0-for-37.4.5`。
5. 发布后在 `versions.tsv` 最上面加一行，提 PR。`install` 工作流会核对每个包的校验值。旧的行保留，除非那个版本不能再用。

同一个官方版本出了新的安装包，只改那一行的包名、地址和 SHA-256。

## 发版

1. 写好 `release/notes-版本号.md`，合并到 `main`。
2. 在 Actions 页面运行 [`release`](../.github/workflows/release.yml)，填版本号，如 `0.1.0-preview.2`。它编译、打包、准备对应源码，再建一个**草稿** Release，附件是安装包、源码包和 `SHA256SUMS`。版本号带 `-` 的标为预发布。
3. 在平板上用草稿里的安装包实测。GitHub 的机器没有 Gunyah，测不了启动。
4. 在 Releases 页面点 Publish。标签这时才创建，指向编译用的那个提交。
5. 把运行摘要里给出的那一行写进 `versions.tsv`，提 PR。合并后一键安装才会用新包。

同一版本号可以重跑：还没公开的草稿会被换掉，手改过的说明也会丢；已经公开的不会动，流程会直接报错。

仓库的 `main` 只维护一个官方版本的补丁；旧版本的源码在对应的 Release 标签里。

## 已核实与待验证

- 已核实（2027-01-02）：稳定通道是 37.3.10（BuildId 16970787），表里的地址、大小和 SHA-1 与 Google 的清单一致。预览通道已有 37.4.5（BuildId 17302827），还没有适配。
- 待验证：Google 会把旧版本的文件保留多久。下载不到时，只能用自己留存的官方文件夹（`ERHAI_OFFICIAL`）安装。
