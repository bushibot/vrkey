# vrkey

A self-hosted WebXR video player that removes chroma-keyed backgrounds so the
subject appears in your own room through headset passthrough.

> **Status: early development.** This is a personal tool built for one specific
> setup over a few days. It is published because the keying approach may be
> useful to someone, not because it is finished, portable or supported. Paths,
> IP addresses and assumptions are hardcoded for the machine it runs on. Expect
> to read the source before it is useful to you. There is no release process,
> no versioning policy and no support.

## Why it exists

Headset players that advertise chroma key almost all key on **hue**. That fails
on a large fraction of real footage, and the failures are not obvious until you
measure them:

- A backdrop measured at `rgb(110,143,175)` is only **37% saturated**. At that
  saturation its hue neighbourhood overlaps grey, shadow and shadowed skin, so a
  hue key cannot separate it — but it is *trivially* separable by RGB distance:
  a tolerance of ±10 keys 97.6% of the frame, and widening to ±60 adds under 1%.
- A different backdrop was one hue across a wide lighting ramp, running from
  `rgb(8,4,46)` in shadow to `rgb(100,109,198)` in the light. That is an RGB
  distance of **206 within the background alone**, so no distance key can cover
  it. The channel difference `B - max(R,G)` stays between +38 and +89 across the
  whole ramp while subject colours sit at −80 to −10, which separates cleanly.
- Footage that is already composited onto black has no colour to key at all, and
  needs a luma key.

So the player offers four key modes — distance, blue difference, green
difference, and luma — and picks one automatically by sampling a decoded frame.

## How it works

- **nginx** serves the media directory with `autoindex_format json`, HTTP range
  requests, TLS from a private CA, and basic auth. A `/fetch/` location proxies
  remote URLs so they arrive same-origin, because a cross-origin video cannot be
  uploaded as a WebGL texture.
- **Raw WebGL**, no dependencies, no CDN. A fullscreen triangle maps ray
  direction to source UV for fisheye180, equirect180, equirect360 and flat
  sources, in mono, side-by-side or over-under.
- **Matte** is supersampled on a rotated grid, because 4:2:0 subsampling puts
  chroma at quarter resolution and makes edges blocky. Erosion uses `smoothstep`
  rather than `min()`, which stair-steps. Despill clamps the dominant channel.
- **Hole filling** samples a ring around each transparent pixel: dark eyes and
  open mouths are the same colour as a dark backdrop, so colour cannot separate
  them, but the backdrop reaches the frame edge while those features are
  enclosed by the subject.
- **Settings are per-file** in `localStorage`, and reachable from an in-headset
  panel driven entirely by the right controller.

## Measured behaviour

On a Pico 4 (PicoBrowser 3.3.54 / Chrome 105): 8192x4096 HEVC decodes with zero
dropped frames. On an iPhone 17 Pro (iOS 18.7): the same file decodes, but
sustained 8K playback drops frames because of texture upload cost, and
`navigator.xr` is absent, so there is no head tracking in a page on iOS at all.
HEVC tagged `hev1` is refused by Safari with `MEDIA_ERR_SRC_NOT_SUPPORTED`;
`-c copy -tag:v hvc1` fixes it without re-encoding.

## Known limitations

- No head tracking on iOS. WebKit has no WebXR, WebHID or WebUSB.
- The `/fetch/` proxy is an open forward proxy to anyone holding the password.
- The PIN gate hides the interface. It is **not** access control; basic auth is.
- Browsers cannot speak SMB. The same files are served over HTTP instead.
- `deploy.sh` and `nginx.conf` contain absolute paths for one specific server.

## Layout

    web/            the player: index.html, app.js, vrui.js, sw.js
    nginx.conf      media serving, auth, TLS, range, proxy
    deploy.sh       syntax-gated deploy with nginx config rollback
    checkrefs.py    catches calls to functions that do not exist
    mkthumbs.sh     left-eye thumbnails via ffmpeg

`node --check` only finds syntax errors; a call to a function that does not
exist is valid syntax and shipped once. `checkrefs.py` exists because of that.

## Licence

MIT.
