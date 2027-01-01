#!/bin/bash
# Build the unmodified Android Emulator for darwin-aarch64.
# usage: build.sh <source-dir> <out-dir> [configure|compile|all]
# DEVELOPER_DIR must point at an Xcode whose macOS SDK is in OSX_SDK_SUPPORTED (see sdk-26.5.patch).
set -euo pipefail
src=$(cd "$1" && pwd); mkdir -p "$2"; out=$(cd "$2" && pwd); step=${3:-all}
: "${DEVELOPER_DIR:?point this at Xcode.app/Contents/Developer}"
cd "$src/external/qemu"
run() { ./android/rebuild.sh --ccache none --target darwin_aarch64 --out "$out" --sdk_build_number 16970787 --task "$1"; }
case $step in
  configure) run Configure ;;
  compile) run Compile ;;
  all) run Configure; run Compile ;;
  *) echo "unknown step: $step" >&2; exit 2 ;;
esac
