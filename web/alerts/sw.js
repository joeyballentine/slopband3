"use strict";
self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (e) => e.waitUntil(self.clients.claim()));

self.addEventListener("push", (e) => {
  let message = {};
  try { message = e.data.json(); } catch (error) {}
  // iPhones take the leave to notify back from a page that shows nothing
  e.waitUntil(self.registration.showNotification(message.title || "Rock Band song queue", {
    body: message.body || "",
    icon: "icon.png",
    tag: "turn",
    renotify: true,
    requireInteraction: true,
    vibrate: [300, 120, 300, 120, 600],
    data: {url: message.url},
  }));
});

self.addEventListener("notificationclick", (e) => {
  e.notification.close();
  if (e.notification.data.url) e.waitUntil(self.clients.openWindow(e.notification.data.url));
});
