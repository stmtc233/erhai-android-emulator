#!/bin/bash
# uninstall.sh: removes what install.sh and get.sh made, for every emulator version, and puts the SDK's official emulator back. AVDs stay.
# 删除 install.sh 和 get.sh 创建的内容（所有版本），还原 SDK 里的官方模拟器，不动 AVD。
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
# The SDK's emulator, where install.sh replaced it for this place. An SDK Manager update has already put a new one there.
while read -r studio; do
  [ "$(sed -n 2p "$studio/emulator" 2>/dev/null | tr -d '\0')" = '# made by erhai-emulator' ] || continue
  grep -qxF "mine=$(printf '%q' "$home/erhai-emulator")" "$studio/emulator" || continue
  [ -f "$studio/emulator.official" ] || { echo "error: missing / 找不到: $studio/emulator.official" >&2; exit 1; }
  mv -f "$studio/emulator.official" "$studio/emulator"
  echo "put back / 已还原: $studio/emulator"
done < <(cat "$home/studio-sdks" 2>/dev/null)
for dir in ${made[@]+"${made[@]}"}; do rm -rf "${dir:?}"; echo "removed / 已删除: $dir"; done
# The line that install.sh added for this place. Written in place: the file may be a link into someone's dotfiles.
line="export PATH=\"\$PATH\":$(printf '%q' "$home/bin")    # erhai-emulator"
for rc in "$HOME/.zshrc" "$HOME/.bash_profile" "$HOME/.profile"; do
  if grep -qxF "$line" "$rc" 2>/dev/null; then
    rest=$(grep -vxF "$line" "$rc" || true; echo .)    # the dot keeps empty lines at the end
    printf '%s' "${rest%.}" > "$rc"
    echo "removed from / 已从中删除 PATH 设置: $rc"
  fi
done
rm -f "$home/erhai-emulator" "$home/uninstall.sh" "$home/last-avd" "$home/studio-sdks"
rmdir "$home" 2>/dev/null || true
