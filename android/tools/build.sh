#!/bin/sh
# Runs INSIDE the vrkey build container. /src = repo, /sdk = Android SDK,
# /gradle = GRADLE_USER_HOME, /out = Gradle + CMake scratch (all on the cache pool).
set -eu
GRADLE_VER=8.11.1
export ANDROID_SDK_ROOT=/sdk/android
export ANDROID_HOME=/sdk/android
export GRADLE_USER_HOME=/gradle
# Keep the debug keystore across throwaway containers, or every rebuild changes
# the APK signature and the headset refuses the update with
# INSTALL_FAILED_UPDATE_INCOMPATIBLE. HOME alone is not enough: the JVM takes
# user.home from the passwd entry (/root), which is where AGP looks.
export HOME=/gradle
export JAVA_OPTS="-Duser.home=/gradle"
if [ ! -x "/sdk/gradle-$GRADLE_VER/bin/gradle" ]; then
    echo "== fetching gradle $GRADLE_VER =="
    apt-get -qq update >/dev/null
    apt-get -qq install -y --no-install-recommends unzip curl ca-certificates >/dev/null
    cd /tmp
    curl -sSLO "https://services.gradle.org/distributions/gradle-$GRADLE_VER-bin.zip"
    unzip -q "gradle-$GRADLE_VER-bin.zip" -d /sdk
fi
cd /src/android
exec "/sdk/gradle-$GRADLE_VER/bin/gradle" --no-daemon --console=plain \
    -Duser.home=/gradle -PvrkeyOut=/out "$@"
