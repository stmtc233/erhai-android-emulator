#!/bin/bash
# Puts the Gunyah accelerator into a checkout of external/qemu at the commit that emulator 37.3.10 (BuildId 16970787) is built from.
#   scripts/apply.sh DIR
set -euo pipefail
pin=112a5c5e7954e4d34831d853476da67f35bc2967
[ $# = 1 ] || { sed -n 2,3p "$0"; exit 2; }
here=$(cd "$(dirname "$0")/.." && pwd)
cd "$1"
head=$(git rev-parse HEAD)
[ "$head" = $pin ] || { echo "$1 is at $head, not at $pin" >&2; exit 1; }
git apply --check "$here"/patches/*.patch
git apply "$here"/patches/*.patch
mkdir -p accel/gunyah
cp "$here"/src/gunyah/gunyah-vm.[ch] "$here"/src/gunyah/LICENSE.BSD-2-Clause-Patent accel/gunyah/
cp -R "$here"/src/qemu/. .
