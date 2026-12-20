'use strict';

(() => {
  const api = window.desktopOverlay;
  if (!api?.onVrCapture || new URLSearchParams(location.search).get('desktop') !== '1') return;
  const size = 640;
  let epoch = null, busy = false, hostPaused = false;
  let lastAt = -Infinity, pending = null, dirty = false;
  const schedule = () => {
    if (hostPaused || epoch === null || busy || !dirty || pending !== null) return;
    pending = setTimeout(capture, Math.max(0, 1000 / 30 - (performance.now() - lastAt)));
  };
  async function capture() {
    pending = null;
    if (hostPaused || epoch === null || busy || !window.paintVrHud) return;
    dirty = false;
    const pixels = window.paintVrHud(size);
    busy = true;
    lastAt = performance.now();
    try {
      const accepted = await api.sendVrFrame(epoch, pixels);
      if (!accepted) dirty = true;
    } catch {
      dirty = true;
    } finally {
      busy = false;
      if (!hostPaused && epoch !== null) schedule();
    }
  }
  api.onVrCapture(value => {
    epoch = value;
    if (epoch === null) { clearTimeout(pending); pending = null; }
    else { dirty = true; schedule(); }
  });
  if (typeof api.onPowerState === 'function') {
    api.onPowerState(payload => {
      const mode = typeof payload === 'string' ? payload : payload?.mode;
      if (mode === 'pause' || mode === 'release') {
        hostPaused = true;
        clearTimeout(pending);
        pending = null;
      } else if (mode === 'active') {
        hostPaused = false;
        dirty = true;
        schedule();
      }
    });
  }
  window.addEventListener('overlay-frame', () => { dirty = true; schedule(); });
})();
