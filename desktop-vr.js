'use strict';

const fs = require('node:fs');
const path = require('node:path');
const { execFile, spawn } = require('node:child_process');
const { randomBytes } = require('node:crypto');
const { promisify } = require('node:util');
const execute = promisify(execFile);

const MODE = { off: 0, openxr: 1, steamvr: 2 };
const TRACKING = { head: 0, fixed: 1 };
const HEADER_BYTES = 56;
const SIGNATURE = 0x32524f53; // SOR2
const POSITION_DEFAULTS = { x: 0, y: -.35, distance: 1.15 };
const ANGLE_DEFAULTS = { yaw: 0, pitch: 0, roll: 0 };
const SIZE = 640;
const BYTES = SIZE * SIZE * 4;
const KEY = 'HKCU\\Software\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit';

const finiteFloat = value => Number.isFinite(value) && Number.isFinite(Math.fround(value));
const validWidth = value => finiteFloat(value) && Math.fround(value) > 0;

function validVrPlacement(input) {
  return Object.hasOwn(TRACKING, input?.tracking) && validWidth(input.width)
    && Object.keys(POSITION_DEFAULTS).every(name => finiteFloat(input[name]))
    && Object.keys(ANGLE_DEFAULTS).every(name => Number.isFinite(input[name]));
}

function normalizeVr(input = {}) {
  return {
    mode: Object.hasOwn(MODE, input?.mode) ? input.mode : 'off',
    tracking: Object.hasOwn(TRACKING, input?.tracking) ? input.tracking : 'head',
    width: validWidth(input?.width) ? input.width : .55,
    ...Object.fromEntries(Object.entries(POSITION_DEFAULTS)
      .map(([name, fallback]) => [name, finiteFloat(input?.[name]) ? input[name] : fallback])),
    ...Object.fromEntries(Object.entries(ANGLE_DEFAULTS)
      .map(([name, fallback]) => [name, Number.isFinite(input?.[name]) ? input[name] : fallback]))
  };
}

function orientation({yaw, pitch, roll}) {
  const angles = [yaw, pitch, roll].map(value => (value % 360) * Math.PI / 360);
  const [sy, sx, sz] = angles.map(Math.sin);
  const [cy, cx, cz] = angles.map(Math.cos);
  // Hamilton product qY * qX * qZ, in the VR right-handed axes.
  return [
    cy * sx * cz + sy * cx * sz,
    sy * cx * cz - cy * sx * sz,
    cy * cx * sz - sy * sx * cz,
    cy * cx * cz + sy * sx * sz
  ];
}

function createVr(root, changed) {
  const runtime = path.join(root, 'runtime');
  const exe = path.join(runtime, 'SimRacingVrHost.exe');
  const manifest = path.join(runtime, 'SimRacingOpenXR.json');
  const reg = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32', 'reg.exe');
  let wanted = normalizeVr(), child = null, active = null, closing = false, disposing = false;
  let key = 0, phase = 'off', retry = null, writing = false, lastHeader = null;
  let registration = Promise.resolve();
  let anchorRequest = randomBytes(4).readUInt32LE(0) || 1;
  const renewAnchorRequest = () => { anchorRequest = ((anchorRequest + 1) >>> 0) || 1; };
  const installed = () => fs.existsSync(exe) && fs.existsSync(manifest);
  const update = next => { if (next !== phase) { phase = next; changed(); } };
  function launch() {
    if (disposing || child || wanted.mode === 'off') return;
    if (!installed()) { update('missing'); return; }
    active = wanted.mode;
    const running = child = spawn(exe, [active], { stdio: ['pipe', 'pipe', 'ignore'], windowsHide: true });
    update('starting');
    let output = '';
    running.stdout.setEncoding('utf8');
    running.stdout.on('data', part => {
      output += part;
      let newline;
      while ((newline = output.indexOf('\n')) >= 0) {
        const status = output.slice(0, newline).trim();
        output = output.slice(newline + 1);
        if (!closing && running === child && /^(?:openxr-(?:ready|legacy)|steam-(?:unavailable|create-failed|device-failed|texture-failed|ready|submitted))$/.test(status))
          update(status);
      }
    });
    running.stdin.on('error', () => {});
    running.on('error', () => { if (running === child && !disposing) update('host-failed'); });
    running.once('close', () => {
      if (child !== running) return;
      child = null;
      active = null;
      writing = false;
      lastHeader = null;
      const switching = closing;
      closing = false;
      if (disposing || wanted.mode === 'off') return;
      if (switching) launch();
      else {
        update('host-failed');
        retry = setTimeout(launch, 1800);
      }
    });
    changed();
  }

  function configure(value) {
    const next = normalizeVr(value);
    const switched = wanted.mode !== next.mode;
    const moved = JSON.stringify(next) !== JSON.stringify(wanted);
    if (!moved) return;
    if (switched || (wanted.tracking !== 'fixed' && next.tracking === 'fixed'))
      renewAnchorRequest();
    wanted = next;
    // A change of position re-exports the current layout even without telemetry.
    key++;
    lastHeader = null;
    clearTimeout(retry);
    if (switched && child && active !== wanted.mode) {
      closing = true;
      child.stdin.end();
    }
    if (wanted.mode === 'off') update('off');
    else if (!child) launch();
    changed();
  }

  function reanchor() {
    if (disposing || wanted.mode === 'off' || wanted.tracking !== 'fixed') return false;
    renewAnchorRequest();
    key++;
    lastHeader = null;
    changed();
    return true;
  }

  function registerOpenXr(enabled) {
    const change = async () => {
      if (enabled) {
        if (!installed()) throw Error('缺少 VR 运行组件。');
        const args = [KEY, '/v', manifest, '/reg:64'];
        try {
          const current = await execute(reg, ['query', ...args], { windowsHide: true });
          if (/REG_DWORD\s+0x0\s*$/im.test(current.stdout)) return;
        } catch (error) {
          if (error.code !== 1) throw error;
        }
        await execute(reg, ['add', KEY, '/v', manifest, '/t', 'REG_DWORD', '/d', '0', '/f', '/reg:64'], { windowsHide: true });
      } else {
        const args = [KEY, '/v', manifest, '/reg:64'];
        try { await execute(reg, ['query', ...args], { windowsHide: true }); }
        catch (error) { if (error.code === 1) return; throw error; }
        await execute(reg, ['delete', ...args, '/f'], { windowsHide: true });
      }
    };
    const result = registration.then(change);
    registration = result.catch(() => {});
    return result;
  }

  function frame(epoch, pixels) {
    if (epoch !== key || !child || closing || writing || active !== wanted.mode || (pixels !== null && pixels?.byteLength !== BYTES))
      return false;
    const header = Buffer.alloc(HEADER_BYTES);
    header.writeUInt32LE(SIGNATURE, 0);
    header.writeUInt32LE(MODE[active], 4);
    header.writeUInt32LE(pixels === null ? 0 : BYTES, 8);
    [wanted.width, wanted.x, wanted.y, wanted.distance].forEach((value, index) => header.writeFloatLE(value, 12 + 4 * index));
    orientation(wanted).forEach((value, index) => header.writeFloatLE(value, 32 + 4 * index));
    header.writeUInt32LE(TRACKING[wanted.tracking], 48);
    header.writeUInt32LE(anchorRequest, 52);
    const packet = pixels === null ? header : Buffer.concat([header, Buffer.from(pixels)]);
    const running = child;
    writing = true;
    return new Promise(resolve => {
      running.stdin.write(packet, error => {
        if (running === child) {
          writing = false;
          if (!error && !closing && epoch === key) {
            lastHeader = pixels === null ? null : Buffer.from(header);
            if (lastHeader) {
              lastHeader.writeUInt32LE(0, 8);
              lastHeader.writeUInt32LE(1, 28);
            }
          }
        }
        resolve(!error);
      });
    });
  }

  // An unchanged HUD needs to remain visible even after telemetry pauses.
  const lease = setInterval(() => {
    if (!lastHeader || !child || closing || writing || active !== wanted.mode) return;
    const running = child;
    writing = true;
    running.stdin.write(lastHeader, () => { if (running === child) writing = false; });
  }, 650);

  function dispose() {
    disposing = true;
    clearTimeout(retry);
    clearInterval(lease);
    child?.stdin.end();
  }
  return {
    configure, reanchor, registerOpenXr, frame, dispose,
    pause: () => { lastHeader = null; key++; },
    demand: () => child && !closing && active === wanted.mode ? key : null,
    state: () => ({ ...wanted, phase, installed: installed() })
  };
}

module.exports = { createVr, normalizeVr, validVrPlacement };
