#!/bin/sh
# Builds target/signed, target/irq, target/linux and target/memory (ad-hoc signed, only com.apple.security.hypervisor) and target/unsigned (as signed, no entitlement).
# MACOS_REPO: a checkout of onepluspad-2pro-macos >= 1.2.0. NDK: an Android NDK, whose clang and lld build the guests.
set -eu
cd "$(dirname "$0")"
: "${MACOS_REPO:?set MACOS_REPO to a checkout of onepluspad-2pro-macos}"
: "${NDK:=$HOME/Library/Android/sdk/ndk/28.2.13676358}"
bin=$(echo "$NDK"/toolchains/llvm/prebuilt/*/bin)
ln -sfn "$MACOS_REPO/userland/virt/gunyah" vendor-gunyah

mkdir -p target/guest
for source in guest/start.S guest/irq.c; do
  "$bin/clang" --target=aarch64-none-elf -ffreestanding -fno-pic -mgeneral-regs-only -mstrict-align -mno-outline-atomics -O2 -Wall -Wextra \
    -c "$source" -o "target/guest/$(basename "${source%.*}").o"
done
"$bin/ld.lld" -T guest/guest.ld target/guest/start.o target/guest/irq.o -o target/guest/irq.elf
"$bin/llvm-objcopy" -O binary target/guest/irq.elf target/guest/irq.bin
"$bin/aarch64-linux-android35-clang" -static -O2 -Wall -Wextra guest/init.c -o target/guest/init
"$bin/llvm-strip" target/guest/init

library=../../src/gunyah/gunyah-vm.c   # the C library and its tests: target/boot, target/vcpu
cc -std=c99 -Wall -Wextra -O2 c/boot.c $library -framework IOKit -o target/boot
cc -std=c99 -Wall -Wextra -O2 -DGUNYAH_TEST_WIDEN c/vcpu.c c/guest.S $library -framework IOKit -o target/vcpu
cc -std=c99 -Wall -Wextra -O2 c/reserve.c -framework IOKit -o target/reserve
cc -std=c99 -Wall -Wextra -O2 -DGUNYAH_TEST_RESERVED -include mach/mach_vm.h -include IOKit/IOKitLib.h -include c/reserved.h \
  c/boot.c $library -framework IOKit -o target/boot-reserved
codesign -f -s - --entitlements hypervisor.entitlements target/boot target/vcpu target/reserve target/boot-reserved

cargo build --release
cp target/release/gunyah-tests target/unsigned
codesign -f -s - target/unsigned
for program in gunyah-tests:signed irq:irq linux:linux memory:memory; do
  cp "target/release/${program%:*}" "target/${program#*:}"
  codesign -f -s - --entitlements hypervisor.entitlements "target/${program#*:}"
  codesign --verify --strict "target/${program#*:}"
done
