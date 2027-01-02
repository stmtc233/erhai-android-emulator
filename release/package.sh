#!/bin/bash
# package.sh VERSION FILES NOTICES OUT: packs a release from files that are already built.
#   FILES: emulator, qemu/, lib64/ as baseline/package.sh packs them.
#   NOTICES: the official emulator directory that FILES go over, for NOTICE.txt, NOTICE.csv and the version that install.sh asks for.
set -euo pipefail
[ $# = 4 ] || { sed -n 2,4p "$0"; exit 2; }
here=$(cd "$(dirname "$0")/.." && pwd) version=$1 out=$4
files=$(cd "$2" && pwd) notices=$(cd "$3" && pwd)
prop() { sed -n "s/^Pkg\.$1=//p" "$notices/source.properties" | tr -d '\r'; }
emulator=$(prop Revision) build=$(prop BuildId)
[ -n "$emulator" ] && [ -n "$build" ] || { echo "no version in $notices/source.properties" >&2; exit 1; }
name=erhai-emulator-$version-for-$emulator    # one package for each official version
sum() { if command -v sha256sum >/dev/null; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }
mkdir -p "$out"; out=$(cd "$out" && pwd)
[ ! -e "$out/$name" ] || { echo "$out/$name exists" >&2; exit 1; }
mkdir -p "$out/$name/files" "$out/$name/licenses"; cd "$out/$name"
cp -RL "$files/." files/
(cd files && find . -type f | sed 's|^\./||' | LC_ALL=C sort | while read -r f; do sum "$f"; done) > SHA256SUMS
echo "$emulator $build" > emulator.version
cp "$here"/release/{install.sh,uninstall.sh,erhai-emulator,README.md} "$here/tests/gunyah/hypervisor.entitlements" .
sed "s/VERSION/$version/" "$here/release/SOURCES.md" > SOURCES.md
cp "$here/LICENSE" licenses/COPYING
cp "$here/src/gunyah/LICENSE.BSD-2-Clause-Patent" "$notices/NOTICE.txt" "$notices/NOTICE.csv" licenses/
chmod -R u=rwX,go=rX .
cd ..
if tar --version | grep -q GNU; then owner="--numeric-owner --owner=0 --group=0"; else owner="--uid 0 --gid 0 --uname root --gname wheel --no-xattrs"; fi
COPYFILE_DISABLE=1 tar $owner -cf - "$name" | xz -T0 -9 > "$name.tar.xz"
sum "$name.tar.xz"
