#!/bin/sh
# Builds target/check.apk, signed with a debug key made here, with the SDK's own tools.
set -eu
cd "$(dirname "$0")"
sdk=${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}
tools=$(ls -d "$sdk"/build-tools/* | tail -1) platform=$(ls -d "$sdk"/platforms/* | tail -1)/android.jar
: "${JAVA_HOME:=$(/usr/libexec/java_home)}"; export JAVA_HOME PATH="$JAVA_HOME/bin:$PATH"
out=../target/app; rm -rf "$out"; mkdir -p "$out/classes"
javac -g -nowarn --release 17 -cp "$platform" -d "$out/classes" src/*.java
"$tools/d8" --debug --min-api 34 --lib "$platform" --output "$out" "$out"/classes/dev/erhai/check/*.class
"$tools/aapt2" link -o "$out/raw.apk" -I "$platform" --manifest AndroidManifest.xml
(cd "$out" && zip -q raw.apk classes.dex)
"$tools/zipalign" -f 4 "$out/raw.apk" "$out/aligned.apk"
key=../target/debug.keystore
[ -f "$key" ] || keytool -genkeypair -keystore "$key" -storepass android -alias debug -dname CN=debug -keyalg RSA -validity 10000 2>/dev/null
"$tools/apksigner" sign --ks "$key" --ks-pass pass:android --out ../target/check.apk "$out/aligned.apk"
