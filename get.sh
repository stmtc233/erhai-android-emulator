#!/bin/bash
# One-command install / 一键安装:
#   curl -fsSL https://raw.githubusercontent.com/stmtc233/erhai-android-emulator/main/get.sh | bash
# Options go after "bash -s --":
#   --list           the official emulator versions that there is a package for / 列出支持的官方模拟器版本
#   --emulator VER   install for this one, such as 37.3.10 / 指定版本
#   --sdk DIR        the Android SDK, default ~/Library/Android/sdk / SDK 路径
# It picks the package that fits the SDK's emulator. If there is none, it takes the newest supported version and downloads
# that official emulator from Google, next to the SDK's, after you accept Google's terms. In the SDK,
# install.sh replaces one file, emulator/emulator, so that Android Studio starts the patched emulator; uninstall.sh puts it back. No root.
# 优先用与 SDK 里模拟器相配的包；没有相配的，就在你接受 Google 条款后另外下载受支持的官方版本。不需要 root。
# SDK 里只替换 emulator/emulator 一个文件，让 Android Studio 启动补丁版，卸载时还原。
# ERHAI_HOME: where to install.  ERHAI_OFFICIAL: an official emulator folder that you already have.
# ERHAI_NO_STUDIO=1: leave the SDK as it is / 不动 SDK，Studio 的按钮就不会用补丁版。
# ERHAI_NO_PATH=1: don't add the erhai-emulator command to the shell's PATH.
# ERHAI_BASE: where versions.tsv and the scripts come from (for tests).
set -euo pipefail
mark=.erhai-emulator    # in every folder that this project's scripts made; only those are ever replaced or removed

fail() { echo "error: $*" >&2; exit 1; }
prop() { sed -n "s/^$2=//p" "$1/source.properties" 2>/dev/null | tr -d '\r' || true; }
is() { [ "$(prop "$1" Pkg.Revision)/$(prop "$1" Pkg.BuildId)" = "$version/$build" ]; }    # is this folder the chosen version?
# discard DIR: removes a folder that these scripts made, and refuses any other
discard() {
  [ -e "${1:?}" ] || return 0
  [ -f "$1/$mark" ] || fail "$1 exists and is not from this script / $1 已存在，且不是本脚本创建的"
  rm -rf "${1:?}"
}
check() { [ -f "$1" ] && [ "$(shasum -a "$2" "$1" | cut -d' ' -f1)" = "$3" ]; }
# fetch URL FILE ALGORITHM SUM: goes on with a download that was cut off, and accepts only the right sum
fetch() {
  check "$2" "$3" "$4" && return
  curl -fL --retry 3 --connect-timeout 20 -C - -# -o "$2" "$1" </dev/null || fail "download failed, run this again to go on / 下载失败，重新运行会接着下载: $1"
  check "$2" "$3" "$4" && return
  : > "$2"    # the next run starts over
  fail "wrong checksum, run this again / 校验不符，请重新运行: $1"
}

main() {
  local base=${ERHAI_BASE:-https://raw.githubusercontent.com/stmtc233/erhai-android-emulator/main/release}
  local home=${ERHAI_HOME:-$HOME/Library/Android/erhai-emulator}
  local sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}} want='' list=''
  while [ $# -gt 0 ]; do
    case $1 in
      --list) list=1; shift ;;
      --emulator) [ $# -gt 1 ] || fail "--emulator VERSION"; want=$2; shift 2 ;;
      --sdk) [ $# -gt 1 ] || fail "--sdk DIR"; sdk=$2; shift 2 ;;
      *) fail "unknown option / 未知参数: $1 (--list, --emulator VERSION, --sdk DIR)" ;;
    esac
  done

  local table rows
  table=$(curl -fsSL --retry 3 --connect-timeout 20 "$base/versions.tsv" </dev/null) || fail "can't download / 无法下载: $base/versions.tsv"
  rows=$(printf '%s\n' "$table" | grep -v -e '^#' -e '^$') || fail "no versions in / 没有版本信息: $base/versions.tsv"
  if [ -n "$list" ]; then printf '%s\n' "$rows" | awk -F'\t' '{print $1 " (" $2 ")  " $3}'; return; fi

  [ "$(uname -s)/$(uname -m)" = Darwin/arm64 ] || fail "needs macOS on arm64 / 需要 arm64 的 macOS"
  if [ -z "$(ioreg -rc Sm8750Gunyah -d 1)" ]; then
    [ "${ERHAI_NO_DRIVER:-}" = 1 ] || fail "the Sm8750Gunyah driver is not running: this needs a OnePlus Pad 2 Pro with onepluspad-2pro-macos 1.2.0 or later / 没有找到 Sm8750Gunyah 驱动，需要装有 onepluspad-2pro-macos 1.2.0 或更高版本的一加平板 2 Pro"
  fi
  case $home in /*) ;; *) fail "ERHAI_HOME must be an absolute path / ERHAI_HOME 必须是绝对路径" ;; esac
  sdk=$(cd "$sdk" 2>/dev/null && pwd) || fail "no Android SDK there; install Android Studio first, or pass --sdk DIR / 找不到 Android SDK，请先安装 Android Studio，或用 --sdk 指定路径"

  # Which version: the one asked for, or the one of the emulator at hand, or the first in the table.
  local mine row=''
  if [ -n "$want" ]; then
    row=$(printf '%s\n' "$rows" | awk -F'\t' -v w="$want" '$1 == w || $2 == w {print; exit}')
    [ -n "$row" ] || fail "no package for emulator $want, see --list / 没有适用于 $want 的包，用 --list 查看支持的版本"
  else
    mine=$(prop "${ERHAI_OFFICIAL:-$sdk/emulator}" Pkg.BuildId)
    row=$(printf '%s\n' "$rows" | awk -F'\t' -v b="$mine" '$2 == b {print; exit}')
    [ -n "$row" ] || row=$(printf '%s\n' "$rows" | sed -n 1p)
  fi
  local version build package url sum google googlesum
  IFS=$'\t' read -r version build package url sum google googlesum <<<"$row"
  [ -n "$googlesum" ] || fail "versions.tsv: bad line / 格式不对: $version"
  echo "package / 安装包: $package, emulator / 官方模拟器: $version ($build)"

  local work=$home/.download kept=$home/official-$version-$build official
  [ ! -e "$work" ] || [ -f "$work/$mark" ] || fail "$work exists and is not from this script / $work 已存在，且不是本脚本创建的"
  if [ -n "${ERHAI_OFFICIAL:-}" ]; then
    is "$ERHAI_OFFICIAL" || fail "ERHAI_OFFICIAL is not $version ($build) / ERHAI_OFFICIAL 不是 $version ($build)"
    official=$ERHAI_OFFICIAL
  elif is "$sdk/emulator"; then official=$sdk/emulator
  elif is "$kept/emulator"; then official=$kept/emulator
  else
    download_official
    official=$kept/emulator
  fi

  mkdir -p "$work"; : > "$work/$mark"
  fetch "$url" "$work/$package.tar.xz" 256 "$sum"
  discard "$work/package"; mkdir "$work/package"; : > "$work/package/$mark"
  tar -xf "$work/$package.tar.xz" -C "$work/package"
  # The programs are the package's; the scripts are the newest ones, so that changes in them don't need a new package.
  local script
  for script in install.sh uninstall.sh erhai-emulator; do
    curl -fsSL --retry 3 --connect-timeout 20 -o "$work/package/$package/$script" "$base/$script" </dev/null || fail "can't download / 无法下载: $base/$script"
  done
  echo "$version $build" > "$work/package/$package/emulator.version"
  ERHAI_HOME=$home ERHAI_OFFICIAL=$official bash "$work/package/$package/install.sh" "$sdk" </dev/null
  discard "$work"
}

# Uses main's variables. Google's terms are for the person who installs to accept: no option or variable answers this.
download_official() {
  local zip=$work/${google##*/} answer=''
  { exec 3</dev/tty; } 2>/dev/null || fail "the official emulator $version has to be downloaded and Google's terms accepted: run this in a terminal, or unpack $google yourself and set ERHAI_OFFICIAL to its emulator folder / 需要下载官方模拟器并接受 Google 的条款：请在终端里运行，或自行下载解压后用 ERHAI_OFFICIAL 指定其中的 emulator 目录"
  cat <<EOF

The SDK's emulator is not $version, so that version has to be downloaded from Google (about 420 MB, 1.3 GB unpacked).
It goes to $kept, not into your SDK.
SDK 里的模拟器不是 $version，需要从 Google 另外下载（约 420 MB，解压后 1.3 GB）。不会放进 SDK。

  $google
  Android SDK License Agreement / Android SDK 许可协议: https://developer.android.com/studio/terms

EOF
  printf "Have you read Google's terms, and do you accept them? / 你是否已阅读并接受 Google 的条款？ [yes/no] "
  read -r answer <&3 || true
  exec 3<&-
  [ "$answer" = yes ] || fail "not accepted, nothing installed / 未接受条款，没有安装"
  mkdir -p "$work"; : > "$work/$mark"
  fetch "$google" "$zip" 1 "$googlesum"
  echo "unpacking / 解压"
  discard "$work/new"; mkdir "$work/new"; : > "$work/new/$mark"
  unzip -q "$zip" -d "$work/new" </dev/null
  is "$work/new/emulator" || fail "the download is not $version ($build) / 下载的不是 $version ($build)"
  discard "$kept"; mv "$work/new" "$kept"
}

main "$@"    # last, so that half a download of this script does nothing
