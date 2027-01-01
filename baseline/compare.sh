#!/bin/bash
# Compare a built emulator directory with the official one: linked libraries, undefined symbols, Qt version, entitlements, files.
# usage: compare.sh <official-emulator-dir> <built-emulator-dir>
set -u
a=$1; b=$2
files() { (cd "$1" && find . -type f | grep -vE '_CodeSignature|package.xml' | sort); }
echo "## files only in official / only in build"; diff <(files "$a") <(files "$b") | grep '^[<>]'
qt() { find "$1/lib64/qt/lib" -name 'libQt6Core*.dylib' -type f | head -1 | xargs strings -a 2>/dev/null | grep -m1 '^Qt [0-9]'; }
echo "## Qt"; echo "official: $(qt "$a")"; echo "build:    $(qt "$b")"
for f in emulator qemu/darwin-aarch64/qemu-system-aarch64 qemu/darwin-aarch64/qemu-system-aarch64-headless $(cd "$a" && ls lib64/*.dylib); do
    [ -f "$b/$f" ] || { echo "## $f: MISSING"; continue; }
    lib() { otool -L "$1" | tail -n +2 | sed 's/^[[:space:]]*//; s/, current version [0-9.]*//' | sort; }
    sym() { nm -u "$1" 2>/dev/null | sort -u; }
    ver() { otool -l "$1" | awk '/LC_BUILD_VERSION/{p=1} p&&/minos|sdk/{printf "%s %s ",$1,$2} /ntools/{p=0}'; }
    l=$(diff <(lib "$a/$f") <(lib "$b/$f")); s=$(diff <(sym "$a/$f") <(sym "$b/$f"))
    echo "## $f: official $(ver "$a/$f")$(stat -f%z "$a/$f") B, build $(ver "$b/$f")$(stat -f%z "$b/$f") B; otool -L $([ -z "$l" ] && echo same || echo differs); nm -u +$(grep -c '^>' <<<"$s") -$(grep -c '^<' <<<"$s")"
    [ -z "$l" ] || echo "$l"
    [ -z "$s" ] || grep '^[<>]' <<<"$s" | head -${MAX:-15}
done
for d in "$a" "$b"; do echo "## entitlements $d"; codesign -d --entitlements - --xml "$d/qemu/darwin-aarch64/qemu-system-aarch64" 2>&1 | grep -oE '<key>[^<]*|not signed.*|flags=[^ ]*'; codesign -dv "$d/qemu/darwin-aarch64/qemu-system-aarch64" 2>&1 | grep -E 'flags|Signature'; done
