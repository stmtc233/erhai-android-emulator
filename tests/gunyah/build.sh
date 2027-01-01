#!/bin/sh
# Builds target/signed (ad-hoc, only com.apple.security.hypervisor) and target/unsigned (the same program, no entitlement).
# MACOS_REPO: a checkout of onepluspad-2pro-macos >= 1.2.0.
set -eu
cd "$(dirname "$0")"
: "${MACOS_REPO:?set MACOS_REPO to a checkout of onepluspad-2pro-macos}"
ln -sfn "$MACOS_REPO/userland/virt/gunyah" vendor-gunyah
cargo build --release
cp target/release/gunyah-tests target/unsigned
cp target/release/gunyah-tests target/signed
codesign -f -s - target/unsigned
codesign -f -s - --entitlements hypervisor.entitlements target/signed
codesign --verify --strict target/signed
