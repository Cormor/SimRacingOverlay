#pragma once
#include <string>

namespace sro {

// Builds the document-created preload script that exposes the exact window.desktopOverlay
// contract from desktop-preload.js (all 48 methods & event channels), plus:
//  - Frameless custom titlebar drag & double-click maximize for manager.html (.lx-window-bar)
//  - Synchronous saveLayoutNow via local token-authenticated loopback endpoint
//  - Zero-Base64 binary sendVrFrame via local token-authenticated loopback endpoint
//  - Read-only ComponentRuntime/ComponentBuiltins catalog helper for zero-drift C++ component host
inline std::wstring BuildPreloadScript(int bridgePort, int ipcPort, const std::string& ipcToken, bool isManager) {
    std::string js = R"JS((function(){
'use strict';
if (window !== window.top) return;
const BRIDGE_PORT = )JS" + std::to_string(bridgePort) + R"JS(;
const expectedA = 'http://127.0.0.1:' + BRIDGE_PORT;
const expectedB = 'http://localhost:' + BRIDGE_PORT;
const locOrigin = (window.location && window.location.origin) || '';
const locHref = (window.location && window.location.href) || '';
let originOk = (locOrigin === expectedA || locOrigin === expectedB);
if (!originOk && (locHref === 'about:blank' || locHref === '')) {
  // Same-origin window.open('manager.html?...') runs DocumentCreated on initial about:blank
  // and reuses that Window global when committing manager.html without re-running preload.
  try {
    const opOrigin = window.opener && !window.opener.closed && window.opener.location && window.opener.location.origin;
    if (opOrigin === expectedA || opOrigin === expectedB) originOk = true;
  } catch {}
}
if (!originOk) return;
if (window.desktopOverlay && window.__sroNativePreload) return;
window.__sroNativePreload = true;
const IPC_PORT = )JS" + std::to_string(ipcPort) + R"JS(;
const IPC_TOKEN = ")JS" + ipcToken + R"JS(";
const IS_MANAGER = )JS" + std::string(isManager ? "true" : "false") + R"JS(;
const _fetch = window.fetch.bind(window);
const _XHR = window.XMLHttpRequest;
const _JSONStringify = JSON.stringify;
const _JSONParse = JSON.parse;
const wv = window.chrome && window.chrome.webview;
if (!wv) return;

let nextId = 1;
const pending = new Map();
const listeners = new Map();

wv.addEventListener('message', function(ev) {
  const msg = ev && ev.data;
  if (!msg || typeof msg !== 'object') return;
  if (msg.replyId !== undefined) {
    const entry = pending.get(msg.replyId);
    if (!entry) return;
    pending.delete(msg.replyId);
    if (msg.rejected) entry.reject(new Error(msg.error || 'IPC failed'));
    else entry.resolve(msg.data);
    return;
  }
  if (typeof msg.event === 'string') {
    const set = listeners.get(msg.event);
    if (set && set.size) {
      for (const fn of Array.from(set)) {
        try { fn(msg.payload); } catch (e) { console.error('[SRO IPC listener]', msg.event, e); }
      }
    }
  }
});

function invoke(op, ...args) {
  if (IS_MANAGER) {
    return _fetch('http://127.0.0.1:' + IPC_PORT + '/ipc', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', 'X-Host-Token': IPC_TOKEN },
      body: _JSONStringify({ op, args })
    }).then(r => r.json()).then(msg => {
      if (msg && msg.rejected) throw new Error(msg.error || 'IPC failed');
      return msg ? msg.data : undefined;
    });
  }
  return new Promise((resolve, reject) => {
    const id = nextId++;
    pending.set(id, { resolve, reject });
    try {
      wv.postMessage({ id, op, args });
    } catch (e) {
      pending.delete(id);
      reject(e);
    }
  });
}

function send(op, ...args) {
  if (IS_MANAGER) {
    try {
      _fetch('http://127.0.0.1:' + IPC_PORT + '/ipc', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', 'X-Host-Token': IPC_TOKEN },
        body: _JSONStringify({ op, args, oneWay: true })
      }).catch(() => {});
    } catch {}
    return;
  }
  try { wv.postMessage({ op, args, oneWay: true }); } catch {}
}

function on(name, fn) {
  if (typeof fn !== 'function') return () => {};
  let set = listeners.get(name);
  if (!set) { set = new Set(); listeners.set(name, set); }
  set.add(fn);
  return () => { set.delete(fn); };
}

function saveLayoutNow(layout) {
  try {
    const xhr = new _XHR();
    xhr.open('POST', 'http://127.0.0.1:' + IPC_PORT + '/sync/layout-save', false);
    xhr.setRequestHeader('Content-Type', 'application/json');
    xhr.setRequestHeader('X-Host-Token', IPC_TOKEN);
    xhr.send(_JSONStringify(layout));
    if (xhr.status >= 200 && xhr.status < 300) return _JSONParse(xhr.responseText);
    return { ok: false, error: 'HTTP ' + xhr.status };
  } catch (e) {
    return { ok: false, error: String(e && e.message || e) };
  }
}

async function sendVrFrame(epoch, pixels) {
  try {
    const body = pixels === null ? new Uint8Array(0)
      : (pixels instanceof ArrayBuffer ? pixels
        : (ArrayBuffer.isView(pixels) ? pixels.buffer.slice(pixels.byteOffset, pixels.byteOffset + pixels.byteLength) : null));
    if (body === null) return false;
    const res = await _fetch('http://127.0.0.1:' + IPC_PORT + '/vr-frame?epoch=' + encodeURIComponent(String(epoch)), {
      method: 'POST',
      headers: { 'X-Host-Token': IPC_TOKEN },
      body
    });
    if (!res.ok) return false;
    return (await res.json()) === true;
  } catch {
    return false;
  }
}

Object.defineProperty(window, 'desktopOverlay', {
  configurable: false,
  enumerable: true,
  writable: false,
  value: Object.freeze({
    getFh6Relay: () => invoke('fh6-relay-state'),
    configureFh6Relay: value => invoke('fh6-relay-configure', value),
    getFh6Capture: () => invoke('fh6-capture-state'),
    configureFh6Capture: value => invoke('fh6-capture-configure', value),
    onFh6Capture: fn => on('fh6-capture-state', fn),
    onFh6Handoff: fn => on('fh6-handoff', fn),
    onVrCapture: fn => on('vr-capture', fn),
    sendVrFrame,
    configureVr: value => invoke('vr-configure', value),
    reanchorVr: () => invoke('vr-reanchor'),
    components: () => invoke('components-catalog'),
    applyComponents: request => invoke('components-apply', request),
    getUpdateState: () => invoke('updates-state'),
    checkUpdates: () => invoke('updates-check'),
    downloadUpdate: kind => invoke('updates-download', kind),
    importUpdate: () => invoke('updates-import'),
    applyUpdate: () => invoke('updates-apply'),
    installUpdate: () => invoke('updates-install'),
    clearUpdateModules: () => invoke('updates-clear'),
    openUpdateRelease: () => invoke('updates-release'),
    onUpdateState: fn => on('updates-state', fn),
    onDrawDemand: fn => on('ui-draw-demand', fn),
    reportTrayState: value => send('tray-input-state', value),
    listWheelFaces: () => invoke('wheel-list'),
    downloadWheelFace: id => invoke('wheel-download', id),
    onLayoutChanged: fn => on('layout-change', fn),
    onWheelResourcesChanged: fn => on('wheel-resources-change', fn),
    onScene: fn => on('scene-change', fn),
    onPage: fn => on('ui-page', fn),
    onReference: fn => on('ui-reference', fn),
    onManagerState: fn => on('manager-state', fn),
    onSuspended: fn => on('manager-suspended', fn),
    onPowerState: fn => on('power-state', fn),
    ackPowerIdle: seq => send('power-idle-ack', seq),
    getShortcuts: () => invoke('shortcuts-get'),
    setShortcut: (action, accelerator) => invoke('shortcut-set', action, accelerator),
    setShortcutRecording: active => invoke('shortcuts-recording', active),
    getLayoutShortcut: () => invoke('layout-shortcut-get'),
    setLayoutShortcutRecording: active => invoke('layout-shortcut-recording', active),
    setLayoutShortcut: accelerator => invoke('layout-shortcut-set', accelerator),
    setSceneDragging: (value, regions) => invoke('scene-dragging', value, regions),
    getSceneInputDiagnostics: () => invoke('scene-input-diagnostics'),
    setSceneInputCapture: value => invoke('scene-input-capture', value),
    setReferenceInteraction: value => invoke('reference-interaction', value),
    onSceneInputCancelled: fn => on('scene-input-cancelled', fn),
    getManagerState: () => invoke('manager-state'),
    windowAction: action => invoke('window-action', action),
    setDesktopVisible: value => invoke('desktop-visible', value),
    selectDisplay: index => invoke('display-select', index),
    setDashboardPage: page => invoke('dashboard-page', page),
    setReference: value => invoke('ui-reference', value),
    openManager: page => send('manager-open', page),
    saveLayoutNow,
    saveLayout: layout => invoke('layout-save', layout),
    finishEditing: () => send('edit-finish')
  })
});

// Zero-drift component catalog & selection validation helper (runs pure declaration logic on HUD page)
window.__sroCatalogCompute = function(snapshot, extraPackages, validateRequest) {
  try {
    if (!window.ComponentRuntime || !window.ComponentBuiltins) {
      return { error: '组件运行时尚未初始化', components: [] };
    }
    const registry = window.ComponentBuiltins.install(
      window.ComponentRuntime.createRegistry(),
      window.PedalTraction || null
    );
    for (const pack of (extraPackages || [])) {
      for (const d of (pack.definitions || [])) {
        registry.register(d.kind, Object.assign({}, d,
          (d.kind === 'algorithm' || d.kind === 'animation') ? { create: () => { throw new Error('目录不执行组件代码'); } } : {},
          d.kind === 'presentation' ? { draw: () => { throw new Error('目录不绘制组件'); } } : {}
        ));
      }
    }
    if (validateRequest) {
      return registry.validateSelection(validateRequest);
    }
    const data = registry.catalog(snapshot && snapshot.selection ? snapshot.selection : {});
    for (const c of data.components) {
      c.compatibility = [];
      for (const a of c.algorithms)
        for (const p of c.presentations)
          for (const n of c.animations)
            for (const t of c.themes) {
              const choice = { algorithm: a.id, presentation: p.id, animation: n.id, theme: t.id };
              const v = registry.validateSelection(Object.assign({}, data.selection, { [c.id]: choice }));
              c.compatibility.push(Object.assign({}, choice, { ok: v.ok, reason: v.error || null }));
            }
    }
    return Object.assign({}, data, {
      revision: snapshot ? snapshot.revision : 'builtin',
      packages: (snapshot && snapshot.packages ? snapshot.packages : []).map(p => ({ id: p.id, version: p.version, source: p.source })),
      error: data.error || null
    });
  } catch (e) {
    return { error: String(e && e.message || e), components: [] };
  }
};

// Async Promise bridge so C++ host can reliably await JS Promises (WebView2 ExecuteScript does not await Promises)
window.__sroCallAsync = function(callId, exprFn) {
  Promise.resolve().then(exprFn).then(
    val => { send('__async-reply', callId, true, val); },
    err => { send('__async-reply', callId, false, String(err && err.message || err)); }
  );
};

// Frameless custom titlebar drag (threshold >4px), double-click maximize & 8-way edge/corner resize
if (IS_MANAGER) {
  let isMaximized = false;
  let isResizable = true;
  function clearResizeCursor() {
    if (document.documentElement && document.documentElement.style.cursor) {
      document.documentElement.style.cursor = '';
    }
  }
  function applyResizeState(st) {
    if (!st || typeof st !== 'object') return;
    if (typeof st.maximized === 'boolean') isMaximized = st.maximized;
    if (typeof st.resizable === 'boolean') isResizable = st.resizable;
    if (isMaximized || !isResizable) clearResizeCursor();
  }
  on('manager-state', applyResizeState);

  window.addEventListener('DOMContentLoaded', function() {
    if ((window.location && window.location.href) === 'about:blank') return;
    if (window.__sroMgrDomBound) return;
    window.__sroMgrDomBound = true;
    invoke('manager-state').then(applyResizeState).catch(() => {});
    const BORDER = 6;
    function canResize() {
      if (isMaximized || !isResizable) return false;
      if (document.body && document.body.classList && document.body.classList.contains('direct-edit-mode')) return false;
      return true;
    }
    function isOnScrollbar(e) {
      let el = (e.target && e.target.nodeType === 1) ? e.target : (e.target && e.target.parentElement ? e.target.parentElement : null);
      while (el && el !== document.documentElement) {
        const vDiff = el.offsetWidth - el.clientWidth;
        const hDiff = el.offsetHeight - el.clientHeight;
        if (vDiff > 2 || hDiff > 2) {
          const rect = el.getBoundingClientRect();
          if (vDiff > 2 && e.clientX >= rect.right - vDiff && e.clientX <= rect.right &&
              e.clientY >= rect.top && e.clientY <= rect.bottom) {
            const ov = getComputedStyle(el).overflowY;
            if (ov === 'auto' || ov === 'scroll' || ov === 'overlay') return true;
          }
          if (hDiff > 2 && e.clientY >= rect.bottom - hDiff && e.clientY <= rect.bottom &&
              e.clientX >= rect.left && e.clientX <= rect.right) {
            const ov = getComputedStyle(el).overflowX;
            if (ov === 'auto' || ov === 'scroll' || ov === 'overlay') return true;
          }
        }
        el = el.parentElement;
      }
      return false;
    }
    function isEdgeExcluded(e) {
      const target = e.target;
      if (target && target.closest && target.closest('button, input, select, textarea, a, [role="button"], .lx-window-actions, .lx-collapse-rail')) {
        return true;
      }
      return isOnScrollbar(e);
    }
    function hitEdge(x, y) {
      if (!canResize()) return null;
      const w = window.innerWidth, h = window.innerHeight;
      const l = x < BORDER, r = x >= w - BORDER, t = y < BORDER, b = y >= h - BORDER;
      if (t && l) return { dir: 4, cur: 'nwse-resize' }; // WMSZ_TOPLEFT
      if (t && r) return { dir: 5, cur: 'nesw-resize' }; // WMSZ_TOPRIGHT
      if (b && l) return { dir: 7, cur: 'nesw-resize' }; // WMSZ_BOTTOMLEFT
      if (b && r) return { dir: 8, cur: 'nwse-resize' }; // WMSZ_BOTTOMRIGHT
      if (l) return { dir: 1, cur: 'ew-resize' };        // WMSZ_LEFT
      if (r) return { dir: 2, cur: 'ew-resize' };        // WMSZ_RIGHT
      if (t) return { dir: 3, cur: 'ns-resize' };        // WMSZ_TOP
      if (b) return { dir: 6, cur: 'ns-resize' };        // WMSZ_BOTTOM
      return null;
    }
    window.addEventListener('mousemove', function(e) {
      if (!canResize() || isEdgeExcluded(e)) {
        clearResizeCursor();
        return;
      }
      const hit = hitEdge(e.clientX, e.clientY);
      document.documentElement.style.cursor = hit ? hit.cur : '';
    });
    window.addEventListener('mousedown', function(e) {
      if (e.button !== 0 || !canResize() || isEdgeExcluded(e)) return;
      const hit = hitEdge(e.clientX, e.clientY);
      if (hit) {
        e.preventDefault();
        e.stopPropagation();
        send('window-resize-start', hit.dir);
      }
    }, true);

    const bar = document.querySelector('.lx-window-bar');
    if (!bar) return;
    function isNoDrag(target) {
      return !!(target && target.closest && target.closest('button, input, select, textarea, a, [data-window-command], .lx-window-actions'));
    }
    bar.addEventListener('dblclick', function(e) {
      if (e.button !== 0 || isNoDrag(e.target)) return;
      e.preventDefault();
      invoke('window-action', 'maximize');
    });
    let dragStart = null;
    bar.addEventListener('mousedown', function(e) {
      if (e.button !== 0 || e.detail >= 2 || isNoDrag(e.target) || (canResize() && !isEdgeExcluded(e) && hitEdge(e.clientX, e.clientY))) return;
      dragStart = { x: e.screenX, y: e.screenY };
    });
    window.addEventListener('mousemove', function(e) {
      if (!dragStart) return;
      if ((e.buttons & 1) === 0) { dragStart = null; return; }
      if (Math.hypot(e.screenX - dragStart.x, e.screenY - dragStart.y) > 4) {
        dragStart = null;
        send('window-drag-start');
      }
    });
    window.addEventListener('mouseup', function() { dragStart = null; });
    window.addEventListener('blur', function() { dragStart = null; });
  });
}
})();
)JS";

    std::wstring out;
    int len = MultiByteToWideChar(CP_UTF8, 0, js.data(), static_cast<int>(js.size()), nullptr, 0);
    if (len > 0) {
        out.resize(static_cast<size_t>(len));
        MultiByteToWideChar(CP_UTF8, 0, js.data(), static_cast<int>(js.size()), out.data(), len);
    }
    return out;
}

}  // namespace sro
