#!/bin/bash
# Run a build in the capped, throwaway vrkey build container (from claude-admin).
#   android/tools/in-container.sh :app:assembleDebug
set -euo pipefail
exec docker run --rm --name vrkey-build-$$ --memory 6g --cpus 6 \
    -v /mnt/cache/appdata/vrkey-build/sdk:/sdk \
    -v /mnt/cache/appdata/vrkey-build/gradle:/gradle \
    -v /mnt/cache/appdata/vrkey-build/out:/out \
    -v /mnt/user/appdata/claude-admin/config/workspace/vrkey:/src \
    eclipse-temurin:21-jdk sh /src/android/tools/build.sh "$@"
