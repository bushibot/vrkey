#!/bin/sh
# Installs the Android SDK/NDK into the mounted /sdk volume. Runs INSIDE the
# vrkey build container (eclipse-temurin:21-jdk), not on claude-admin.
set -eu
CLT=commandlinetools-linux-13114758_latest.zip
export ANDROID_SDK_ROOT=/sdk/android
SDKM="$ANDROID_SDK_ROOT/cmdline-tools/latest/bin/sdkmanager"

if [ ! -x "$SDKM" ]; then
    echo "== installing command line tools =="
    apt-get -qq update
    apt-get -qq install -y --no-install-recommends unzip curl ca-certificates >/dev/null
    mkdir -p "$ANDROID_SDK_ROOT/cmdline-tools" /tmp/clt
    cd /tmp/clt
    curl -sSLO "https://dl.google.com/android/repository/$CLT"
    unzip -q "$CLT"
    rm -rf "$ANDROID_SDK_ROOT/cmdline-tools/latest"
    mv cmdline-tools "$ANDROID_SDK_ROOT/cmdline-tools/latest"
else
    apt-get -qq update >/dev/null 2>&1 || true
    apt-get -qq install -y --no-install-recommends unzip curl ca-certificates >/dev/null 2>&1 || true
fi

yes | "$SDKM" --sdk_root="$ANDROID_SDK_ROOT" --licenses >/dev/null 2>&1 || true

echo "== resolving newest packages =="
LIST=$("$SDKM" --sdk_root="$ANDROID_SDK_ROOT" --list 2>/dev/null | sed 's/|.*//' | tr -d ' ')
pick() { echo "$LIST" | grep -E "^$1\$" | sort -V | tail -1; }
NDK=$(pick 'ndk;27\.[0-9.]+')
BT=$(pick 'build-tools;35\.0\.[0-9]+')
PLAT='platforms;android-35'
CM=$(pick 'cmake;3\.22\.[0-9.]+')
echo "ndk=$NDK build-tools=$BT platform=$PLAT cmake=$CM"
[ -n "$NDK" ] && [ -n "$BT" ] && [ -n "$CM" ] || { echo "FATAL: could not resolve package names"; exit 1; }

echo "== installing =="
"$SDKM" --sdk_root="$ANDROID_SDK_ROOT" "platform-tools" "$PLAT" "$BT" "$NDK" "$CM"
echo "== done =="
du -sh "$ANDROID_SDK_ROOT"
ls "$ANDROID_SDK_ROOT"
