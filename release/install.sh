#!/bin/bash
# install.sh [SDK]: makes a copy of the official Android Emulator in SDK, default ~/Library/Android/sdk, which must be the version in emulator.version,
# puts this package's Gunyah build over it and signs that on this machine.
# Android Studio only starts SDK/emulator/emulator, so that one file becomes a script that starts the copy. The official file stays
# next to it as emulator.official, and uninstall.sh puts it back. ERHAI_NO_STUDIO=1 leaves the SDK as it is.
# ERHAI_OFFICIAL: the official emulator's folder, when it is not SDK/emulator (the SDK Manager may have a newer one by now).
# No root. Outside ~/Library/Android/erhai-emulator (or ERHAI_HOME) it only adds one line to the shell's startup file, so that
# erhai-emulator works in every folder; ERHAI_NO_PATH=1 leaves that out. Run it again to update.
# 把 SDK 里的官方模拟器复制一份，覆盖本包的文件并在本机签名。不需要 root。
# SDK 里只把 emulator/emulator 换成启动补丁版的脚本，Android Studio 才会用它；原文件留作 emulator.official，卸载时还原。
# ERHAI_NO_STUDIO=1：不动 SDK。
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
read -r version build < "$here/emulator.version"
home=${ERHAI_HOME:-$HOME/Library/Android/erhai-emulator}
sdk=${1:-${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}}
mark=.erhai-emulator    # in every folder that this script made; only those are ever replaced or removed
fail() { echo "error: $*" >&2; exit 1; }

[ "$(uname -s)/$(uname -m)" = Darwin/arm64 ] || fail "needs macOS on arm64 / 需要 arm64 的 macOS"
case $home in /*) ;; *) fail "ERHAI_HOME must be an absolute path / ERHAI_HOME 必须是绝对路径" ;; esac
sdk=$(cd "$sdk" 2>/dev/null && pwd) || fail "no Android SDK there, pass its path: install.sh SDK / 找不到 Android SDK，请把路径作为参数传入"
official=${ERHAI_OFFICIAL:-$sdk/emulator}
[ -f "$official/source.properties" ] || fail "no emulator in $official; install 'Android Emulator' with Android Studio's SDK Manager / 这里没有模拟器，请先用 SDK Manager 安装"
found=$(sed -n 's/^Pkg\.Revision=//p' "$official/source.properties" | tr -d '\r') foundbuild=$(sed -n 's/^Pkg\.BuildId=//p' "$official/source.properties" | tr -d '\r')
[ "$found/$foundbuild" = "$version/$build" ] || fail "the emulator in $official is $found ($foundbuild), this package only fits $version ($build) / 模拟器版本不符，本包只适用于 $version ($build)。见 README 的“版本不符”"
if [ -z "$(ioreg -rc Sm8750Gunyah -d 1)" ]; then
  [ "${ERHAI_NO_DRIVER:-}" = 1 ] || fail "the Sm8750Gunyah driver is not running: this needs a OnePlus Pad 2 Pro with onepluspad-2pro-macos 1.2.0 or later / 没有找到 Sm8750Gunyah 驱动，需要装有 onepluspad-2pro-macos 1.2.0 或更高版本的一加平板 2 Pro"
fi
(cd "$here/files" && shasum -a 256 -c --quiet ../SHA256SUMS) || fail "the package is damaged, download it again / 安装包已损坏，请重新下载"

dir=$home/$version-$build new=$home/.new-$version-$build
if [ -e "$dir" ] && [ ! -f "$dir/$mark" ]; then fail "$dir exists and is not from this script / $dir 已存在，且不是本脚本创建的"; fi
if [ -e "$new" ] && [ ! -f "$new/$mark" ]; then fail "$new exists and is not from this script / $new 已存在，且不是本脚本创建的"; fi
running=$(ps -axo command=)
case $running in *"$dir/"*) fail "the emulator is running, close it first / 模拟器正在运行，请先关闭" ;; esac

echo "copying / 复制: $official"
rm -rf "${new:?}"; mkdir -p "$new"; : > "$new/$mark"
cp -Rc "$official/." "$new/"     # clones on APFS: fast, and takes almost no space
rm -f "$new/emulator.official"
echo "signing / 签名"
# Ad hoc, without the hardened runtime, and with the hypervisor's entitlement only, which opens the driver.
while read -r _ file; do
  rm -f "${new:?}/$file"         # a new file: the kernel remembers the signature of an old one
  mkdir -p "$(dirname "$new/$file")"
  cp "$here/files/$file" "$new/$file"
  xattr -c "$new/$file"
  case $file in
    lib64/*) chmod 644 "$new/$file"; codesign -f -s - "$new/$file" 2>/dev/null || fail "codesign: $file" ;;
    *) chmod 755 "$new/$file"; codesign -f -s - --entitlements "$here/hypervisor.entitlements" "$new/$file" 2>/dev/null || fail "codesign: $file" ;;
  esac
  codesign --verify --strict "$new/$file" || fail "codesign: $file"
done < "$here/SHA256SUMS"
mkdir -p "$new/erhai-licenses"
cp -R "$here/licenses/." "$new/erhai-licenses/"
cp "$here/SOURCES.md" "$new/erhai-licenses/"
"$new/emulator" -version >/dev/null 2>&1 || fail "the copy doesn't start / 装好的模拟器无法运行"

rm -rf "${dir:?}"; mv "$new" "$dir"
# The launcher finds the SDK again: the copy is not inside it.
sed "s|^sdk=.*|sdk=$(printf '%q' "$sdk" | sed 's/[&|\\]/\\&/g')|; s|^dir=.*|dir=$(printf '%q' "$dir" | sed 's/[&|\\]/\\&/g')|" "$here/erhai-emulator" > "$home/erhai-emulator"
cp "$here/uninstall.sh" "$home/uninstall.sh"
chmod 755 "$home/erhai-emulator" "$home/uninstall.sh"

# The command gets a folder of its own, because everything in a folder on PATH becomes a command.
bin=$home/bin command=$(printf '%q' "$home/erhai-emulator") hint=''
if [ "${ERHAI_NO_PATH:-}" != 1 ] && { [ ! -e "$bin" ] || [ -f "$bin/$mark" ]; }; then
  mkdir -p "$bin"; : > "$bin/$mark"; ln -sfn ../erhai-emulator "$bin/erhai-emulator"
  case ${SHELL:-} in */bash) rc=$HOME/.bash_profile; [ -f "$rc" ] || rc=$HOME/.profile ;; *) rc=$HOME/.zshrc ;; esac
  line="export PATH=\"\$PATH\":$(printf '%q' "$bin")    # erhai-emulator"
  if grep -qxF "$line" "$rc" 2>/dev/null; then command=erhai-emulator
  elif { [ ! -s "$rc" ] || [ -z "$(tail -c 1 "$rc")" ] || echo >> "$rc"; } 2>/dev/null && { printf '%s\n' "$line" >> "$rc"; } 2>/dev/null; then
    command=erhai-emulator
  else echo "warning: can't write $rc, so use the full path / 无法写入 $rc，请用完整路径启动" >&2
  fi
  case :$PATH: in *":$bin:"*) ;; *) [ "$command" != erhai-emulator ] || hint="(in a new terminal window / 在新开的终端窗口里)" ;; esac
fi
# Android Studio's start, Run and Debug buttons: see uninstall.sh for the way back.
studio=$sdk/emulator list=$home/studio-sdks tag='# made by erhai-emulator'
if [ "${ERHAI_NO_STUDIO:-}" != 1 ] && [ -f "$studio/emulator" ]; then
  grep -qxF "$studio" "$list" 2>/dev/null || printf '%s\n' "$studio" >> "$list"    # first, so that uninstall.sh knows it in any case
  official_is_kept=''
  if [ "$(sed -n 2p "$studio/emulator" 2>/dev/null | tr -d '\0')" = "$tag" ]; then official_is_kept=1; fi    # from an earlier install
  {
    printf '#!/bin/bash\n%s\n' "$tag"
    printf 'mine=%q\n' "$home/erhai-emulator"
    printf '%s\n' '[ ! -x "$mine" ] || exec "$mine" "$@"' 'exec "${0%/*}/emulator.official" "$@"'
  } > "$studio/.emulator.new" && chmod 755 "$studio/.emulator.new" || fail "can't write to / 无法写入: $studio"
  [ -n "$official_is_kept" ] || ln -f "$studio/emulator" "$studio/emulator.official"    # a second name, so there is always an emulator
  mv -f "$studio/.emulator.new" "$studio/emulator"
  echo "Android Studio now starts this one / Android Studio 现在会启动补丁版: $studio/emulator"
fi
cat <<EOF

installed / 已安装: $dir
start / 启动:          $command    $hint
remove / 卸载:         $(printf '%q' "$home/uninstall.sh")
EOF
