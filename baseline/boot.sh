#!/bin/bash
# Boot the API 37 AVD with a given emulator directory and report whether it reaches the home screen.
# usage: LAB=<dir with sdk/ avd/ home/> boot.sh <emulator-dir> <log-dir> [port]   (EXTRA="-no-window" adds options)
set -eu
emu=$(cd "$1" && pwd); mkdir -p "$2"; logs=$(cd "$2" && pwd); port=${3:-5660}
export ANDROID_SDK_ROOT=$LAB/sdk ANDROID_HOME=$LAB/sdk ANDROID_EMULATOR_HOME=$LAB/home ANDROID_USER_HOME=$LAB/home
export ANDROID_AVD_HOME=$LAB/avd ANDROID_ADB_SERVER_PORT=5078   # keep away from other adb servers
adb() { "$LAB/sdk/platform-tools/adb" -s "emulator-$port" "$@"; }
prop() { adb shell getprop "$1" 2>/dev/null | tr -d '\r'; }
t0=$(date +%s)
"$emu/emulator" -avd base -port "$port" -wipe-data -no-snapshot -no-audio -no-boot-anim -no-metrics -show-kernel -verbose \
    -gpu swiftshader -feature Minigbm,-Vulkan,-GuestAngle ${EXTRA:-} > "$logs/emulator.log" 2>&1 &
pid=$!
trap 'kill $pid 2>/dev/null || true' EXIT
for _ in $(seq 180); do [ "$(prop sys.boot_completed)" = 1 ] && break; kill -0 $pid; sleep 1; done
[ "$(prop sys.boot_completed)" = 1 ] || { echo "FAIL: not booted in 180 s"; exit 1; }
echo "boot_completed after $(( $(date +%s) - t0 )) s"
for _ in $(seq 30); do adb shell dumpsys window 2>/dev/null | grep -m1 mCurrentFocus | grep -qi launcher && break; sleep 1; done
adb shell dumpsys window | grep -m1 mCurrentFocus
adb shell 'getprop ro.build.fingerprint; getprop ro.hardware.gralloc; dumpsys SurfaceFlinger | grep -m1 ^GLES'
sleep 30; adb exec-out screencap -p > "$logs/home.png"
adb emu kill > /dev/null; wait $pid; echo "emulator exit code $?"
