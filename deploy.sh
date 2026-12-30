#!/bin/sh
# Gate every deploy on a syntax check — a broken app.js makes the page blank.
set -e
cd "$(dirname "$0")"
for f in web/app.js web/vrui.js; do node --check "$f" || { echo "ABORT: $f"; exit 1; }; done
# node --check finds syntax errors only; a missing paintSwatch() shipped once.
python3 checkrefs.py web/app.js web/vrui.js || { echo "ABORT: undefined call"; exit 1; }
# stamp the build so the headset can report which version it is running
printf '{"commit":"%s","dirty":%s,"built":"%s"}\n' \
  "$(git rev-parse --short HEAD 2>/dev/null || echo none)" \
  "$(git diff --quiet 2>/dev/null && echo false || echo true)" \
  "$(date -u +%Y-%m-%dT%H:%MZ)" > web/version.json

docker run --rm -v /mnt/user/appdata/claude-admin/config/workspace/vrkey:/src:ro \
                -v /mnt/user/appdata/vrkey:/dst alpine sh -c '
  cat /src/web/index.html > /dst/web/index.html
  cat /src/web/black.html > /dst/web/black.html
  cat /src/web/manifest.json > /dst/web/manifest.json
  cat /src/web/sw.js > /dst/web/sw.js
  cat /src/web/version.json > /dst/web/version.json
  cat /src/web/icon-192.png > /dst/web/icon-192.png
  cat /src/web/icon-512.png > /dst/web/icon-512.png
  cat /src/web/app.js     > /dst/web/app.js
  cat /src/web/vrui.js    > /dst/web/vrui.js
  cat /src/nginx.conf     > /dst/nginx.conf'
if docker exec vrkey nginx -t >/dev/null 2>&1; then
  docker exec vrkey nginx -s reload
  cp nginx.conf nginx.conf.bak            # last config known to load
  echo "deployed ok"
else
  echo "nginx -t FAILED - rollback of nginx.conf:"
  docker exec vrkey nginx -t 2>&1 | tail -3
  # stamp the build so the headset can report which version it is running
printf '{"commit":"%s","dirty":%s,"built":"%s"}\n' \
  "$(git rev-parse --short HEAD 2>/dev/null || echo none)" \
  "$(git diff --quiet 2>/dev/null && echo false || echo true)" \
  "$(date -u +%Y-%m-%dT%H:%MZ)" > web/version.json

docker run --rm -v /mnt/user/appdata/claude-admin/config/workspace/vrkey:/src:ro \
                  -v /mnt/user/appdata/vrkey:/dst alpine \
                  sh -c 'cat /src/nginx.conf.bak > /dst/nginx.conf'
  exit 1
fi
