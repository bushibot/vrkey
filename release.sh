#!/bin/bash
# vrkey release script - builds APK and creates GitHub release
set -e

VERSION="${1:-$(date +%Y%m%d-%H%M)}"
TAG="v$VERSION"

echo "Building vrkey $VERSION..."

# Build on Unraid
ssh root@192.168.1.99 "
cd /mnt/user/appdata/claude-admin/config/workspace/vrkey &&
docker run --rm --memory 6g --cpus 6 \
  -e ANDROID_HOME=/sdk/android \
  -v /mnt/cache/appdata/vrkey-build/sdk:/sdk \
  -v /mnt/cache/appdata/vrkey-build/gradle:/gradle \
  -v /mnt/cache/appdata/vrkey-build/out:/out \
  -v /mnt/user/appdata/claude-admin/config/workspace/vrkey:/src \
  eclipse-temurin:21-jdk \
  sh -c 'cd /src/android && /sdk/gradle-8.11.1/bin/gradle --no-daemon :app:assembleDebug && cp /out/app/outputs/apk/debug/app-debug.apk /src/vrkey.apk'
"

# Copy APK locally
scp root@192.168.1.99:/mnt/user/appdata/claude-admin/config/workspace/vrkey/vrkey.apk /opt/data/vrkey/vrkey.apk

# Push code to GitHub
cd /opt/data/vrkey
git add android/ vrkey.apk
git commit -m "vrkey: release $VERSION" || true
git push origin master

# Create GitHub release and upload APK using curl
TOKEN=$(bw list items --search github | jq -r '.[] | select(.name == "GitHub - claude-admin gh CLI token (bushibot)") | .fields[] | select(.name == "Token") | .value')

# Check if release exists
RELEASE_JSON=$(curl -s -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/bushibot/vrkey/releases/tags/v$VERSION")
if echo "$RELEASE_JSON" | jq -e '.id' > /dev/null 2>&1; then
    RELEASE_ID=$(echo "$RELEASE_JSON" | jq -r '.id')
    echo "Release exists: https://github.com/bushibot/vrkey/releases/tag/v$VERSION"
else
    # Create release
    RELEASE_JSON=$(curl -s -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json"         -d '{"tag_name": "v'$VERSION'", "name": "vrkey '$VERSION'", "body": "Build with all fixes"}'         "https://api.github.com/repos/bushibot/vrkey/releases")
    RELEASE_ID=$(echo "$RELEASE_JSON" | jq -r '.id')
    echo "Created: https://github.com/bushibot/vrkey/releases/tag/v$VERSION"
fi

# Delete existing APK if present
ASSETS_JSON=$(curl -s -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/bushibot/vrkey/releases/$RELEASE_ID/assets")
ASSET_ID=$(echo "$ASSETS_JSON" | jq -r '.[] | select(.name == "vrkey.apk") | .id')
if [ "$ASSET_ID" != "null" ]; then
    curl -s -X DELETE -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/bushibot/vrkey/releases/assets/$ASSET_ID" > /dev/null
    echo "Deleted existing APK $ASSET_ID"
fi

# Upload APK
UPLOAD_RESULT=$(curl -s -X POST -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/vnd.android.package-archive"     --data-binary @/opt/data/vrkey/vrkey.apk     "https://uploads.github.com/repos/bushibot/vrkey/releases/$RELEASE_ID/assets?name=vrkey.apk")
APK_URL=$(echo "$UPLOAD_RESULT" | jq -r '.browser_download_url')
echo "APK: $APK_URL"

echo "Done. Install on headset:"
echo "  adb install -r /opt/data/vrkey/vrkey.apk"