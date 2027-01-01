#!/bin/bash
# Count the emulator's stage-2 mappings (hv_vm_map / unmap / protect) while Android boots and draws.
#   run.sh build                                  tracer and probe APK
#   run.sh trace NAME PORT [emulator options...]  wipe AVD "NAME", boot it, run the workload, shut it down
# LAB is a directory of copies: sdk/{emulator,platform-tools,system-images,platforms} and avd/NAME.{ini,avd}.
# The user's own SDK is only read, for the build tools. Needs an Apple silicon Mac with HVF.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
LAB=${LAB:?set LAB to the directory with the copied SDK}
USER_SDK=${USER_SDK:-$HOME/Library/Android/sdk}

build() {
    local tools=$USER_SDK/build-tools/37.0.0 jar=$USER_SDK/platforms/android-37.0/android.jar out=$LAB/out
    rm -rf "$out"; mkdir -p "$out"
    clang -Wall -O1 -dynamiclib -framework Hypervisor "$HERE/hvtrace.c" -o "$LAB/libhvtrace.dylib"
    "$tools/aapt2" link -I "$jar" --manifest "$HERE/app/AndroidManifest.xml" -o "$out/u.apk"
    javac --release 17 -cp "$jar" -d "$out/c" "$HERE/app/src/x/gfx/Main.java"
    "$tools/d8" --lib "$jar" --min-api 30 --output "$out" $(find "$out/c" -name '*.class')
    (cd "$out" && zip -q u.apk classes.dex)
    "$tools/zipalign" -f 4 "$out/u.apk" "$out/a.apk"
    keytool -genkeypair -keystore "$out/k.jks" -storepass android -keypass android -alias k -dname CN=test -keyalg RSA 2>/dev/null
    "$tools/apksigner" sign --ks "$out/k.jks" --ks-pass pass:android --out "$LAB/gfxprobe.apk" "$out/a.apk"
}

trace() {
    local name=$1 port=$2; shift 2
    local logs=$LAB/logs/$name adb="$LAB/sdk/platform-tools/adb -s emulator-$port"
    export ANDROID_SDK_ROOT=$LAB/sdk ANDROID_HOME=$LAB/sdk ANDROID_EMULATOR_HOME=$LAB/home ANDROID_USER_HOME=$LAB/home
    export ANDROID_AVD_HOME=$LAB/avd ANDROID_ADB_SERVER_PORT=5077   # keep away from the user's own adb server
    rm -rf "$logs"; mkdir -p "$logs"
    # Start the emulator directly: nohup or env would be a protected binary, and dyld then drops the injection.
    HVTRACE_DIR=$logs DYLD_INSERT_LIBRARIES=$LAB/libhvtrace.dylib "$LAB/sdk/emulator/emulator" -avd "$name" -port "$port" \
        -wipe-data -no-snapshot -no-audio -no-boot-anim -no-metrics -show-kernel -verbose "$@" > "$logs/emulator.log" 2>&1 &
    local pid=$!
    trap "kill $pid 2>/dev/null || true" EXIT
    count() { echo "$(date +%s) $1: $(grep -c ' map ' "$logs"/hvtrace.qemu-system-*.log) map, $(grep -c ' unmap ' "$logs"/hvtrace.qemu-system-*.log || true) unmap"; }
    local i
    for i in $(seq 90); do
        [ "$($adb shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && break
        kill -0 $pid; sleep 1
    done
    [ "$($adb shell getprop sys.boot_completed | tr -d '\r')" = 1 ] || { echo "not booted"; return 1; }
    count "boot_completed"
    $adb shell 'getprop | grep -E "hardware.gralloc|hardware.vulkan|hardware.gltransport|hwcodec"; dumpsys SurfaceFlinger | grep -m1 ^GLES' | cut -c1-200
    # adbd restarts once shortly after boot, so the first attempts may find the device offline.
    for i in $(seq 10); do
        $adb install -r "$LAB/gfxprobe.apk" > "$logs/install.txt" 2>&1 && break
        sleep 1
    done
    grep -q Success "$logs/install.txt" && echo "APK installed"
    sleep 3; $adb exec-out screencap -p > "$logs/home.png"
    # Draw, record the screen as test video, play it back in the app, then rotate (recreates every surface).
    $adb shell 'am start -W -n x.gfx/.Main | grep Status; screenrecord --time-limit 4 --size 720x1280 /data/local/tmp/v.mp4
        cat /data/local/tmp/v.mp4 | run-as x.gfx sh -c "mkdir -p files; cat > files/v.mp4"; am force-stop x.gfx
        am start -W -n x.gfx/.Main | grep Status; sleep 5
        settings put system accelerometer_rotation 0; settings put system user_rotation 1; sleep 3; settings put system user_rotation 0; sleep 6'
    $adb exec-out screencap -p > "$logs/app.png"
    count "app, video, rotation"
    $adb shell 'am start -n com.android.chrome/com.google.android.apps.chrome.Main >/dev/null; sleep 4; am start -a android.settings.SETTINGS >/dev/null
        sleep 2; input swipe 500 1800 500 400; sleep 2; input keyevent HOME; sleep 1'
    count "chrome, settings, home"
    $adb shell 'logcat -d -s gfxprobe; logcat -d | grep -E "Created component .*(avc|h264)"; echo "crashes: $(logcat -b crash -d | grep -c FATAL)"' | grep -v '^---' | cut -c1-170
    $adb emu kill > /dev/null; wait $pid || true
    count "after shutdown"
}

"$@"
