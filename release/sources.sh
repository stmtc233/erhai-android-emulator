#!/bin/bash
# sources.sh VERSION COMMIT OUT: makes OUT/erhai-emulator-VERSION-sources.tar, the source that belongs to a release (see SOURCES.md).
# Downloads about 600 MB from android.googlesource.com. COMMIT: the release's commit of this repository. Needs xz.
set -euo pipefail
[ $# = 3 ] || { sed -n 2,3p "$0"; exit 2; }
here=$(cd "$(dirname "$0")/.." && pwd) version=$1 commit=$2
mkdir -p "$3"; out=$(cd "$3" && pwd)
name=erhai-emulator-$version-sources
export dir=$out/$name site=https://android.googlesource.com
archive=platform/prebuilts/android-emulator-build/archive
mkdir -p "$dir/repositories" "$dir/archives"

repository() {  # the large ones as xz: the whole has to stay small
  local file; file=$(echo "${1#platform/}" | tr / _).tar
  [ ! -s "$dir/repositories/$file.xz" ] && [ ! -s "$dir/repositories/$file.gz" ] || return 0
  curl -sSf --retry 4 -o "$dir/.$file.gz" "$site/$1/+archive/$2.tar.gz"
  gzip -t "$dir/.$file.gz"
  case $1 in
    */external/mesa3d|*/external/webrtc|*/external/boringssl|*/external/qemu)
      gzip -dc "$dir/.$file.gz" | xz -T1 -6 > "$dir/.$file.xz"; rm "$dir/.$file.gz"; mv "$dir/.$file.xz" "$dir/repositories/$file.xz" ;;
    *) mv "$dir/.$file.gz" "$dir/repositories/$file.gz" ;;
  esac
}
export -f repository
awk -F'\t' 'NR > 1 && $1 !~ /prebuilts|deqp|adt-infra|tools\/emulator$/ {print $1, $2}' "$here/baseline/pins.tsv" |
  xargs -P 4 -L 1 bash -c 'set -euo pipefail; repository "$0" "$1"'

pin=$(awk -F'\t' -v p=$archive '$1 == p {print $2}' "$here/baseline/pins.tsv")
for file in PACKAGES.TXT ffmpeg-4.4.2.tar.gz x264-snapshot-20170103-2245.tar.bz2 x264-snapshot-20170103-2245-patches.tar.xz libvpx-v1.11.0.tar.gz \
    glib-2.38.2.tar.xz glib-2.38.2-patches.tar.xz pixman-0.34.0.tar.gz pixman-0.34.0-patches.tar.xz libxml2-2.9.2.tar.gz; do
  [ -s "$dir/archives/$file" ] && continue
  curl -sSf --retry 4 "$site/$archive/+/$pin/$file?format=TEXT" | base64 -d > "$dir/.$file"
  mv "$dir/.$file" "$dir/archives/$file"
done

git -C "$here" archive --prefix=erhai-android-emulator/ -o "$dir/erhai-android-emulator.tar.gz" "$commit"
sed "s/VERSION/$version/" "$here/release/SOURCES.md" > "$dir/README.md"
if tar --version | grep -q GNU; then owner="--numeric-owner --owner=0 --group=0"; else owner="--uid 0 --gid 0 --uname root --gname wheel --no-xattrs"; fi
COPYFILE_DISABLE=1 tar $owner -C "$out" -cf "$out/$name.tar" "$name"
ls -l "$out/$name.tar"
