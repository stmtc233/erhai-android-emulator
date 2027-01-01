# Sources and licenses / 源码与许可

The files in `files/` are a build of the Android Emulator 37.3.10 (BuildId 16970787) with the patch of
[erhai-android-emulator](https://github.com/stmtc233/erhai-android-emulator). QEMU, and therefore these programs as a whole, are under the
GNU GPL version 2 (`licenses/COPYING`). There is no warranty. This is not a product of Google, and Google doesn't support it.

`files/` 里是打了本仓库补丁的 Android Emulator 37.3.10（BuildId 16970787）。QEMU 以 GPL-2.0 发布，因此这些程序整体适用 GPL-2.0，不提供任何担保。这不是 Google 的产品，Google 也不提供支持。

| Files | Built from |
| --- | --- |
| `emulator`, `qemu/`, `lib64/libandroid-emu-shared.dylib`, `lib64/libgfxstream_backend.dylib` | commit `3f9d580` of this repository |
| the other libraries in `lib64/` | commit `526156d`; the patch did not change their sources since |

## Corresponding source / 对应源码

`erhai-emulator-VERSION-sources.tar`, next to this package on the release page, has:

- `repositories/`: the source repositories from android.googlesource.com, each at the commit in `baseline/pins.tsv`, unmodified.
  `external_qemu` is the one that is patched.
- `archives/`: the sources of the GPL and LGPL libraries, and of some others, that AOSP ships as prebuilt static libraries and that are linked in
  (FFmpeg 4.4.2, built with `--enable-gpl` and x264; x264; libvpx; GLib; pixman; libxml2), with AOSP's patches.
- `erhai-android-emulator.tar.gz`: this repository at the release's tag: the patch, new files, `scripts/apply.sh`, and the scripts that build it
  (`baseline/`).

Left out, because nothing of them is in `files/`: compilers and other tools, Qt (the official emulator's own libraries are used), `deqp`,
`adt-infra` and `tools/emulator`. `baseline/fetch.sh` downloads them too.

To build: `baseline/fetch.sh SRC`, apply `baseline/sdk-26.5.patch`, `scripts/apply.sh SRC/external/qemu`, `baseline/build.sh SRC OUT`. See `baseline/README.md`.

## Licenses / 许可文件

- `licenses/COPYING`: GPL-2.0, for QEMU and this repository.
- `licenses/LICENSE.BSD-2-Clause-Patent`: the Gunyah driver layer, ported from onepluspad-2pro-macos.
- `licenses/NOTICE.txt`, `NOTICE.csv`: Google's list of the components in the official emulator and their licenses, from 37.3.10.
