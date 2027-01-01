#!/bin/bash
# uninstall.sh: removes what install.sh made. AVDs, the SDK and the official emulator stay.
# 删除 install.sh 创建的内容，不动 AVD、SDK 和官方模拟器。
set -euo pipefail
home=${ERHAI_HOME:-$HOME/Library/Android/erhai-emulator}
mark=.erhai-emulator
running=$(ps -axo command=)
case $running in *"$home/37.3.10-16970787/"*) echo "error: the emulator is running, close it first / 模拟器正在运行，请先关闭" >&2; exit 1 ;; esac
for dir in "$home"/37.3.10-16970787 "$home"/.new-37.3.10-16970787; do
  if [ -f "$dir/$mark" ]; then rm -rf "${dir:?}"; echo "removed / 已删除: $dir"; fi
done
rm -f "$home/erhai-emulator" "$home/uninstall.sh"
rmdir "$home" 2>/dev/null || true
