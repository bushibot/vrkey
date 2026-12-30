/* Minimal service worker: it exists so the browser will offer to install this
   as an app. It deliberately does NOT cache media, and uses network-first for
   the shell so a deploy is picked up immediately rather than being served
   stale from cache. The cache is only an offline fallback for launching. */
const CACHE = 'vrkey-shell-v1';
const SHELL = ['/', '/app.js', '/vrui.js', '/manifest.json',
               '/icon-192.png', '/icon-512.png'];

self.addEventListener('install', e => {
  e.waitUntil(caches.open(CACHE).then(c => c.addAll(SHELL)).catch(() => {}));
  self.skipWaiting();
});

self.addEventListener('activate', e => {
  e.waitUntil(caches.keys()
    .then(ks => Promise.all(ks.filter(k => k !== CACHE).map(k => caches.delete(k))))
    .then(() => self.clients.claim()));
});

self.addEventListener('fetch', e => {
  const u = new URL(e.request.url);
  // media, listings and reports are never cached or intercepted
  if (u.pathname.startsWith('/media/') || u.pathname.startsWith('/testclips/') ||
      u.pathname.startsWith('/thumbs/') || u.pathname.startsWith('/report/') ||
      e.request.method !== 'GET') return;
  e.respondWith(
    fetch(e.request)
      .then(r => {
        if (r && r.ok && r.type === 'basic') {
          const copy = r.clone();
          caches.open(CACHE).then(c => c.put(e.request, copy)).catch(() => {});
        }
        return r;
      })
      .catch(() => caches.match(e.request).then(m => m || Response.error()))
  );
});
