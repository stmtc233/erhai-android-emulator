#!/bin/bash
# Download only the pinned source that a darwin-aarch64 build reads (about 9 GB, no history), without `repo`.
# fetch.sh takes everything, about 60 GB.
# usage: fetch-min.sh <new-source-dir>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; cd "$1"; export root=$PWD GIT_TERMINAL_PROMPT=0

get() {   # path name sha [sparse patterns...]
  local path=$1 name=$2 sha=$3 filter= try; shift 3
  mkdir -p "$root/$path"; cd "$root/$path"
  git init -q
  git config remote.aosp.url "https://android.googlesource.com/$name"
  if [ $# -gt 0 ]; then
    git config remote.aosp.promisor true
    git config remote.aosp.partialclonefilter blob:none
    git sparse-checkout set --no-cone "$@"
    filter=--filter=blob:none
  fi
  for try in 1 2 3 4 5; do   # googlesource.com limits anonymous clients
    git fetch -q --depth=1 --no-tags $filter aosp "$sha" && git checkout -q --detach "$sha" && break
    [ $try = 5 ] && { echo "FAILED $path" >&2; return 1; }
    sleep $((try * 20))
  done
  [ "$(git rev-parse HEAD)" = "$sha" ] || { echo "WRONG COMMIT $path" >&2; return 1; }
  [ "$path" = external/qemu ] || rm -rf .git   # apply.sh checks the commit of external/qemu
  echo "$path"
}

one() {
  case $1 in
    # No file of these is read by the build (ninja -t inputs, ninja -t deps).
    external/adt-infra|external/deqp|external/mesa3d|tools/emulator|prebuilts/studio/*|prebuilts/bazel/*|\
    prebuilts/android-emulator-build/archive|prebuilts/android-emulator-build/mesa|prebuilts/android-emulator-build/mesa-deps|\
    prebuilts/android-emulator-build/system-images) ;;
    prebuilts/clang/host/darwin-x86) get "$@" '/clang-r596125/' ;;   # the version in gen-android-sdk-toolchain.sh
    prebuilts/android-emulator-build/common) get "$@" '/*' '!linux-*/' '!windows*/' '!win32-*/' ;;
    prebuilts/android-emulator-build/qt) get "$@" '/darwin-aarch64/' '/darwin-aarch64-nowebengine/' '/deps/' ;;
    *) get "$@" ;;
  esac
}
export -f get one

python3 -c 'import sys, xml.etree.ElementTree as e
for p in e.parse(sys.argv[1]).iter("project"): print(p.get("path"), p.get("name"), p.get("revision"))' "$here/emulator-37.3.10-16970787.xml" |
  xargs -P 6 -L 1 bash -c 'set -euo pipefail; one "$@"' _

ln -sf build/bazel/toplevel.bazelrc .bazelrc
ln -sf build/bazel/toplevel.bazelversion .bazelversion
ln -sf external/qemu/toplevel.MODULE.bazel MODULE.bazel
ln -sf external/qemu/toplevel.MODULE.bazel.lock MODULE.bazel.lock
