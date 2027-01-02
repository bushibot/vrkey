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

# Create GitHub release and upload APK (handle existing)
python3 << PYEOF
import json
import urllib.request
import subprocess

# Get GitHub token
r = subprocess.run(['bw', 'list', 'items', '--search', 'github'], capture_output=True)
items = json.loads(r.stdout)
token = None
for it in items:
    if it.get('name') == 'GitHub - claude-admin gh CLI token (bushibot)':
        for f in it.get('fields', []):
            if f.get('name') == 'Token':
                token = f['value']
                break

# Check if release exists
import urllib.error

url = "https://api.github.com/repos/bushibot/vrkey/releases/tags/v$VERSION"
req = urllib.request.Request(url)
req.add_header('Authorization', f'Bearer {token}')

try:
    resp = urllib.request.urlopen(req)
    release = json.loads(resp.read())
    print(f"Release exists: {release['html_url']}")
except urllib.error.HTTPError:
    # Create release
    url = "https://api.github.com/repos/bushibot/vrkey/releases"
data = json.dumps({
    "tag_name": "v$VERSION",
    "name": "vrkey $VERSION",
    "body": "Build with all fixes"
}).encode()

req = urllib.request.Request(url, data=data, method='POST')
req.add_header('Authorization', f'Bearer {token}')
req.add_header('Content-Type', 'application/json')

resp = urllib.request.urlopen(req)
release = json.loads(resp.read())
upload_url = release['upload_url'].replace('{?name,label}', '')
print(f"Release: {release['html_url']}")

# Delete existing APK if present
url = f"{upload_url}?name=vrkey.apk"
req = urllib.request.Request(url)
req.add_header('Authorization', f'Bearer {token}')

try:
    resp = urllib.request.urlopen(req)
    asset = json.loads(resp.read())
    asset_id = asset['id']
    print(f"Deleting existing APK {asset_id}...")
    
    url = f"https://api.github.com/repos/bushibot/vrkey/releases/assets/{asset_id}"
    req = urllib.request.Request(url, method='DELETE')
    req.add_header('Authorization', f'Bearer {token}')
    urllib.request.urlopen(req)
except:
    pass

# Upload APK
with open('/opt/data/vrkey/vrkey.apk', 'rb') as f:
    apk_data = f.read()

req = urllib.request.Request(upload_url, data=apk_data, method='POST')
req.add_header('Authorization', f'Bearer {token}')
req.add_header('Content-Type', 'application/vnd.android.package-archive')
req.add_header('Content-Length', str(len(apk_data)))

resp = urllib.request.urlopen(req)
asset = json.loads(resp.read())
print(f"APK: {asset['browser_download_url']}")
PYEOF

echo "Done. Install on headset:"
echo "  adb install -r /opt/data/vrkey/vrkey.apk"