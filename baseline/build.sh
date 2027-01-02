#!/bin/bash
# Build the unmodified Android Emulator for darwin-aarch64.
# usage: build.sh <source-dir> <out-dir> [configure|compile|install|all]
# "install" makes only OUT/distribution/emulator; "compile" also makes an unstripped copy and the fishtank program. CCACHE=<ccache> uses a compiler cache.
# DEVELOPER_DIR must point at an Xcode whose macOS SDK is in OSX_SDK_SUPPORTED (see sdk-26.5.patch).
set -euo pipefail
src=$(cd "$1" && pwd); mkdir -p "$2"; out=$(cd "$2" && pwd); step=${3:-all}
: "${DEVELOPER_DIR:?point this at Xcode.app/Contents/Developer}"
cd "$src/external/qemu"
run() { ./android/rebuild.sh --ccache "${CCACHE:-none}" --target darwin_aarch64 --out "$out" --sdk_build_number 16970787 --task "$1"; }
case $step in
  configure) run Configure ;;
  compile) run Compile ;;
  install) PATH=$src/prebuilts/ninja/darwin-x86:$PATH ninja -C "$out" install/strip ;;
  all) run Configure; run Compile ;;
  *) echo "unknown step: $step" >&2; exit 2 ;;
esac
