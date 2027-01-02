#!/bin/bash
# Pack the files of a built emulator that differ from the official 37.3.10 directory because they were compiled here.
# usage: package.sh <built-emulator-dir> <official-emulator-dir> <out.tar.xz> headless|window|all
# Symbolic links become regular files. "window" goes on top of "headless"; "all" is both. Unpack over a COPY of the official directory. Third-party prebuilts (Qt, ANGLE, Vulkan, ...) come from that copy.
set -euo pipefail
b=$(cd "$1" && pwd); o=$(cd "$2" && pwd); t=$3; part=$4
libs=$(cd "$b" && find lib64 -maxdepth 1 -name '*.dylib' | sort)
case $part in
  headless) files="qemu/darwin-aarch64/qemu-system-aarch64-headless $libs" ;;
  window) files="emulator qemu/darwin-aarch64/qemu-system-aarch64" ;;
  all) files="emulator qemu/darwin-aarch64/qemu-system-aarch64 qemu/darwin-aarch64/qemu-system-aarch64-headless $libs" ;;
  *) echo "unknown part: $part" >&2; exit 2 ;;
esac
for f in $files; do [ -e "$o/$f" ] || { echo "not in the official directory: $f" >&2; exit 1; }; done
(cd "$b" && shasum -a 256 $files) > "${t%.tar.xz}.files.sha256"
(cd "$b" && COPYFILE_DISABLE=1 tar --no-xattrs -chf - $files) | xz -T0 -9 > "$t"
(cd "$(dirname "$t")" && shasum -a 256 "$(basename "$t")")
