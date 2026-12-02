// SPDX-License-Identifier: AGPL-3.0-only
// Service worker of the IWA. Direct Sockets are available in window and worker contexts of an IWA;
// this worker only caches the app shell so the player starts offline on the LAN.
const SHELL = ['/', '/index.html', '/main.js', '/gmtp-wire.mjs', '/transports/directsockets.mjs', '/transports/common.mjs'];
self.addEventListener('install', (e) => e.waitUntil(caches.open('gmtp-iwa-v1').then((c) => c.addAll(SHELL))));
self.addEventListener('fetch', (e) => e.respondWith(caches.match(e.request).then((r) => r || fetch(e.request))));
