#!/bin/bash
# qemu.sh DIR PACKAGE SHA256 [PACKAGE SHA256]...: DIR becomes a copy of the official emulator with the packages' executables and libraries
# over it, signed here. The official emulator is only read. A DIR that exists is moved aside, never removed.
# qemu.sh add DIR PACKAGE SHA256 [PACKAGE SHA256]...: only puts the packages' files over those in DIR, an earlier copy.
# qemu.sh check DIR: only looks whether every library of the emulator in DIR resolves inside DIR or the system.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
official=${EMULATOR:-$HOME/Library/Android/sdk/emulator}
build=16970787

check() {  # the same search as dyld's with the variables that the launcher sets
  local dir=$1 file name lib bad=0 found
  for file in "$dir"/emulator "$dir"/qemu/darwin-aarch64/qemu-system-aarch64* "$dir"/lib64/*.dylib; do
    [ -f "$file" ] || continue
    while read -r lib; do
      case $lib in
        /usr/lib/*|/System/*) continue ;;
        @rpath/*|@loader_path/*|@executable_path/*) ;;
        *) echo "$(basename "$file"): $lib is outside the emulator" >&2; bad=1; continue ;;
      esac
      name=${lib#@*/}; found=
      for at in lib64 lib64/qt/lib lib64/gles_angle lib64/vulkan; do
        if [ -e "$dir/$at/$name" ] || [ -e "$dir/$at/$(basename "$name")" ]; then found=1; fi
      done
      [ -n "$found" ] || { echo "$(basename "$file"): $lib is missing" >&2; bad=1; }
    done < <(if [ "${file##*.}" = dylib ]; then otool -L "$file" | tail -n +3; else otool -L "$file" | tail -n +2; fi | awk '{print $1}')
  done
  [ $bad = 1 ] || echo "libraries: all resolve inside the emulator or the system"
  return $bad
}

if [ "${1:-}" = check ] && [ $# = 2 ]; then check "$2"; exit; fi
add=; if [ "${1:-}" = add ]; then add=1; shift; fi
[ $# -ge 3 ] && [ $(($# % 2)) = 1 ] || { sed -n 2,5p "$0"; exit 2; }
dir=$1; shift
base=$official; [ -z "$add" ] || base=$dir
grep -q "^Pkg.BuildId=$build" "$base/source.properties" || { echo "the emulator in $base is not build $build" >&2; exit 1; }
[ -z "$add" ] || [ ! "$dir" -ef "$official" ] || { echo "the official emulator is only read" >&2; exit 1; }

mkdir -p "$here/target"
all=$(mktemp -d "$here/target/overlay.XXXXXX")   # every package's files, as they lie in the emulator
while [ $# -gt 0 ]; do
  package=$1 want=$2; shift 2
  got=$(shasum -a 256 "$package" | cut -d' ' -f1)
  [ "$got" = "$want" ] || { echo "$(basename "$package"): SHA-256 is $got, not $want" >&2; exit 1; }
  # Only plain files and folders, all below the package's own folder.
  if tar -tf "$package" | grep -E '^/|(^|/)\.\.(/|$)' || tar -tvf "$package" | grep -v '^[-d]'; then
    echo "$(basename "$package"): unexpected names or types" >&2; exit 1
  fi
  raw=$(mktemp -d "$here/target/package.XXXXXX")
  tar -xf "$package" -C "$raw" --no-same-owner
  root=$(find "$raw" -type d \( -name lib64 -o -name qemu \) | awk '{print length, $0}' | sort -n | head -1 | cut -d' ' -f2-)
  [ -n "$root" ] || { echo "$(basename "$package"): neither qemu/ nor lib64/ in it" >&2; exit 1; }
  for part in qemu lib64; do
    [ ! -d "$(dirname "$root")/$part" ] || cp -R "$(dirname "$root")/$part" "$all/"
  done
  # The launcher lies beside them, in the packages with a window only.
  [ ! -f "$(dirname "$root")/emulator" ] || cp "$(dirname "$root")/emulator" "$all/"
  echo "package: $(basename "$package"), SHA-256 $got"
done

if [ -z "$add" ]; then
  [ ! -e "$dir" ] || mv "$dir" "$dir.$(date +%Y%m%d-%H%M%S)"
  cp -Rc "$official" "$dir"
fi
# Ad hoc and without the hardened runtime: so the process may load libraries of other teams, take DYLD_LIBRARY_PATH and have TCG's memory
# without the exceptions that Google's signature needs. Only the hypervisor's entitlement is left; it opens the Gunyah driver.
while read -r file; do
  [ -e "$dir/$file" ] || echo "new, not in the official emulator: $file"
  mkdir -p "$(dirname "$dir/$file")"
  rm -f "${dir:?}/${file:?}"   # a new file: the kernel remembers the signature of an old one
  cp "$all/$file" "$dir/$file"
  xattr -c "$dir/$file"
  case $(file -b "$dir/$file") in
    *Mach-O*executable*) chmod +x "$dir/$file"; codesign -f -s - --entitlements "$here/hypervisor.entitlements" "$dir/$file" 2>/dev/null ;;
    *Mach-O*) codesign -f -s - "$dir/$file" 2>/dev/null ;;
    *) continue ;;
  esac
  codesign --verify --strict "$dir/$file"
  echo "signed: $file"
done < <(cd "$all" && find emulator qemu lib64 -type f 2>/dev/null)
check "$dir"
