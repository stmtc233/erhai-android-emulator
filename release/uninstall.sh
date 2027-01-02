#!/bin/bash
# uninstall.sh: removes what install.sh and get.sh made, for every emulator version. AVDs, the SDK and the official emulator in it stay.
# 删除 install.sh 和 get.sh 创建的内容（所有版本），不动 AVD、SDK 和 SDK 里的官方模拟器。
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
home=$HOME/Library/Android/erhai-emulator
if [ -f "$here/erhai-emulator" ] && [ ! -f "$here/install.sh" ]; then home=$here; fi    # an installed copy removes the place that it is in
home=${ERHAI_HOME:-$home}
mark=.erhai-emulator    # in every folder that the scripts made; no other folder is removed
made=()
for dir in "$home"/* "$home"/.[!.]*; do
  if [ -f "$dir/$mark" ]; then made+=("$dir"); fi
done
running=$(ps -axo command=)
for dir in ${made[@]+"${made[@]}"}; do
  case $running in *"$dir/"*) echo "error: the emulator is running, close it first / 模拟器正在运行，请先关闭" >&2; exit 1 ;; esac
done
for dir in ${made[@]+"${made[@]}"}; do rm -rf "${dir:?}"; echo "removed / 已删除: $dir"; done
rm -f "$home/erhai-emulator" "$home/uninstall.sh"
rmdir "$home" 2>/dev/null || true
