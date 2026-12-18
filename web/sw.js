// Service worker for the static Mandelbrot Explorer web page.
// Network-first keeps online visitors on the latest build while the cache
// provides offline access to the app shell and WASM modules.
const CACHE_NAME = 'mandelbrot-explorer-static-v1';
const PRECACHE = [
  './',
  './index.html',
  './styles.css',
  './manifest.webmanifest',
  './icons/icon-192.png',
  './icons/icon-512.png',
  './icons/maskable-512.png',
  './src/main.js',
  './src/pool.js',
  './src/worker.js',
  './src/hp-worker.js',
  './src/gpu.js',
  './src/palette.js',
  './src/video.js',
  './vendor/webm-muxer.mjs',
  './wasm/mandelbrot_core.js',
  './wasm/mandelbrot_core.wasm',
  './wasm/mandelbrot_hp.js',
  './wasm/mandelbrot_hp.wasm',
];

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches.open(CACHE_NAME).then(async (cache) => {
      // Cache what is available (the HP WASM module is optional) so a single
      // missing optional asset does not prevent offline support.
      await Promise.all(
        PRECACHE.map(async (asset) => {
          try {
            const response = await fetch(asset, { cache: 'reload' });
            if (response && response.ok) {
              await cache.put(asset, response);
            }
          } catch {
            /* ignore unavailable optional asset */
          }
        }),
      );
    }).then(() => self.skipWaiting()),
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches
      .keys()
      .then((keys) =>
        Promise.all(keys.filter((key) => key !== CACHE_NAME).map((key) => caches.delete(key))),
      )
      .then(() => self.clients.claim()),
  );
});

self.addEventListener('fetch', (event) => {
  const request = event.request;
  if (request.method !== 'GET') return;
  const url = new URL(request.url);
  if (url.origin !== self.location.origin) return;

  event.respondWith(
    fetch(request)
      .then((response) => {
        if (response && response.ok && response.type === 'basic') {
          const copy = response.clone();
          caches
            .open(CACHE_NAME)
            .then((cache) => cache.put(request, copy))
            .catch(() => {});
        }
        return response;
      })
      .catch(async () => {
        const cached = await caches.match(request, { ignoreSearch: true });
        if (cached) return cached;
        if (request.mode === 'navigate') {
          const fallback = await caches.match('./index.html');
          if (fallback) return fallback;
        }
        return Response.error();
      }),
  );
});
