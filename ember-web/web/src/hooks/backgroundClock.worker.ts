// Keep at most one wake-up in flight when a hidden page is throttled.
let awaiting = false;
setInterval(() => {
  if (awaiting) return;
  awaiting = true;
  self.postMessage(null);
}, 8);
self.addEventListener('message', () => { awaiting = false; });
