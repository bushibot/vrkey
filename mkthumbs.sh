#!/bin/sh
# Generate one thumbnail per video under /srv/media into /srv/thumbs,
# mirroring the directory layout. Skips files already done.
# Left eye only (crop iw/2) so VR180/fisheye sources look right.
set -u
SRC=/srv/media
DST=/srv/thumbs
made=0; skipped=0; failed=0

find "$SRC" -type f \( -iname '*.mp4' -o -iname '*.mkv' -o -iname '*.m4v' \) \
  | while IFS= read -r f; do
    rel=${f#$SRC/}
    out="$DST/$rel.jpg"
    if [ -s "$out" ]; then skipped=$((skipped+1)); continue; fi
    mkdir -p "$(dirname "$out")"
    # try 180s in, then 20s, then 1s — long VR scenes often open on black
    ok=0
    for t in 180 20 1; do
      if ffmpeg -nostdin -v error -ss "$t" -i "$f" -frames:v 1 \
           -vf 'crop=iw/2:ih:0:0,scale=400:-1' -q:v 4 -y "$out" 2>/dev/null \
         && [ -s "$out" ]; then ok=1; break; fi
    done
    if [ "$ok" = 1 ]; then
      made=$((made+1)); echo "ok   $rel"
    else
      failed=$((failed+1)); rm -f "$out"; echo "FAIL $rel"
    fi
  done
echo "done."
