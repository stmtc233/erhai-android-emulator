#!/bin/bash
# Download the pinned emulator source, without the parts a macOS arm64 build doesn't use.
# usage: fetch.sh <new-source-dir>      needs `repo` in PATH
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; cd "$1"
repo init -q -u https://android.googlesource.com/platform/manifest -b emu-main-dev --depth=1 --no-clone-bundle </dev/null
cp "$here/emulator-37.3.10-16970787.xml" .repo/manifests/
repo init -q -m emulator-37.3.10-16970787.xml </dev/null
[ "${LIST_ONLY:-}" ] && { repo manifest; exit; }
repo sync -c --no-tags -j8 --fail-fast
# Qt has every platform and its history in one repository: take only the macOS arm64 files.
sha=$(awk '$1 == "platform/prebuilts/android-emulator-build/qt" {print $2}' "$here/pins.tsv")
mkdir -p prebuilts/android-emulator-build/qt; cd prebuilts/android-emulator-build/qt
git init -q
git config remote.aosp.url https://android.googlesource.com/platform/prebuilts/android-emulator-build/qt
git config remote.aosp.promisor true
git config remote.aosp.partialclonefilter blob:none
git sparse-checkout set darwin-aarch64 darwin-aarch64-nowebengine deps
git fetch -q --depth=1 --filter=blob:none aosp "$sha"
git checkout -q --detach "$sha"
