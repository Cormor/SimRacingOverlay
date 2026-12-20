'use strict';

(() => {
  const api = window.desktopOverlay;
  const {NumberStepper, Select, Switch} = window.LixingComponents;
  const find = id => document.getElementById(id);
  const placement = find('vrPlacement');
  const apply = find('vrApply'), status = find('vrStatus'), hint = find('vrHint');
  const enabled = new Switch(find('vrEnabled'), {onChange: update});
  const mode = new Select(find('vrMode'), {
    label: 'VR 模式', value: 'openxr', onChange: update,
    options: [
      {value: 'openxr', label: 'OpenXR（Pimax 等）'},
      {value: 'steamvr', label: 'SteamVR（OpenVR）'}
    ]
  });
  const tracking = new Select(find('vrTracking'), {
    label: '放置方式', value: 'head', onChange: update,
    options: [
      {value: 'head', label: '跟随头显'},
      {value: 'fixed', label: '固定在 VR 空间'}
    ]
  });
  const placementHint = find('vrPlacementHint');
  const reanchor = find('vrReanchor'), recover = find('vrRecover');
  const fields = {
    width: find('vrWidth'), x: find('vrX'), y: find('vrY'), distance: find('vrDistance'),
    yaw: find('vrYaw'), pitch: find('vrPitch'), roll: find('vrRoll')
  };
  const angleFields = new Set(['yaw', 'pitch', 'roll']);

  // VR distances preserve the draft's decimal offset and must survive float32 packing.
  class MeterStepper extends NumberStepper {
    valid(value) {
      const packed = Math.fround(value);
      return super.valid(value) && Number.isFinite(packed) && (this.input !== fields.width || packed > 0);
    }

    next(value, direction) {
      if (!Number.isFinite(value)) return NaN;
      const [mantissa, exponent = '0'] = String(value).split('e');
      const [whole, fraction = ''] = mantissa.split('.');
      const places = fraction.length - Number(exponent);
      const scale = Math.max(1, places);
      const units = BigInt(whole + fraction) * 10n ** BigInt(scale - places);
      const step = BigInt(direction) * 10n ** BigInt(scale - 1);
      return Number(`${units + step}e-${scale}`);
    }
  }

  const steppers = Object.fromEntries(Object.entries(fields).map(([key, input]) => {
    const Stepper = angleFields.has(key) ? NumberStepper : MeterStepper;
    return [key, new Stepper(input, {
      decrement: input.previousElementSibling,
      increment: input.nextElementSibling,
      step: 'any',
      invalidMessage: key === 'width' ? '请输入可用且大于 0 的宽度。' : '请输入有效数值。',
      onChange: update
    })];
  }));
  const labels = {
    off: 'VR 叠加已关闭。',
    'openxr-active': '已连接 OpenXR 会话，正在向头显输出 HUD。',
    'openxr-legacy': '当前 OpenXR 会话只支持跟随头显；重启游戏后可固定在空间。',
    'openxr-ready': 'OpenXR 已就绪；请在游戏中确认头显画面。',
    'steam-ready': 'SteamVR 已连接，等待 HUD 画面。',
    'steam-submitted': '已向 SteamVR 提交 HUD；请在头显中确认。',
    'steam-unavailable': '等待 SteamVR 与头显连接。',
    'steam-create-failed': '无法创建 SteamVR 叠加，正在重试。',
    'steam-device-failed': 'SteamVR 显卡暂不可用，正在重试。',
    'steam-texture-failed': 'SteamVR 未接受画面，正在重试。',
    'host-failed': 'VR 组件未启动，正在重试。',
    starting: '正在启动 VR 组件…',
    missing: '当前安装缺少 VR 组件。'
  };

  let current, dirty = false, saving = false, restart = false, failure = '';
  function show(value) {
    if (!value) return;
    if (!dirty && !saving) {
      enabled.setChecked(value.mode !== 'off');
      if (value.mode !== 'off' && value.mode !== mode.value) mode.update(mode.options, value.mode);
      if (value.tracking !== tracking.value) tracking.update(tracking.options, value.tracking);
      for (const [key, input] of Object.entries(fields)) input.value = value[key];
    }
    placement.hidden = !enabled.checked;
    placementHint.hidden = reanchor.hidden = tracking.value !== 'fixed';
    hint.textContent = mode.value === 'openxr'
      ? restart ? '已启用 OpenXR。若游戏已打开，请重启游戏。' : '首次启用 OpenXR 后，请重启已打开的 VR 游戏。'
      : '启动 SteamVR 后即可连接。';
    status.textContent = failure || labels[value.phase] || '';
    status.hidden = !status.textContent;
    status.dataset.tone = failure || value.phase === 'missing' ? 'danger' : 'info';
    const disabled = !value.installed || saving;
    enabled.button.disabled = mode.button.disabled = tracking.button.disabled = disabled;
    for (const stepper of Object.values(steppers)) {
      stepper.input.disabled = disabled;
      stepper.sync();
    }
    apply.disabled = disabled || !dirty;
    reanchor.disabled = disabled || value.mode === 'off' || value.tracking !== 'fixed' || dirty || !api.reanchorVr;
    recover.disabled = disabled || value.mode === 'off';
  }

  function update() {
    dirty = true;
    failure = '';
    restart = false;
    show(current);
  }

  function placementRequest() {
    const request = {mode: enabled.checked ? mode.value : 'off', tracking: tracking.value};
    for (const [key, stepper] of Object.entries(steppers)) {
      const {input, value} = stepper;
      if (!stepper.valid(value)) {
        if (request.mode === 'off') {
          request[key] = current[key];
          continue;
        }
        const details = input.closest('details');
        if (details) details.open = true;
        const disclosure = input.closest('[data-settings-disclosure]');
        if (disclosure) {
          const toggle = disclosure.querySelector('button[aria-expanded]');
          const fold = disclosure.lastElementChild;
          if (toggle && fold?.hidden) toggle.click();
        }
        input.focus?.();
        input.reportValidity();
        return null;
      }
      request[key] = value;
    }
    return request;
  }

  async function commit(action, errorText) {
    saving = true;
    failure = '';
    show(current);
    try {
      const result = await action();
      if (!result?.ok) throw Error(result?.error || errorText);
      dirty = false;
      restart = result.restart;
      current = result.vr;
    } catch (error) {
      failure = error.message;
    } finally {
      saving = false;
      show(current);
    }
  }

  if (!api?.configureVr) return;
  apply.addEventListener('click', () => {
    if (!current || !dirty || saving) return;
    const request = placementRequest();
    if (request) void commit(() => api.configureVr(request), '未能应用 VR 设置。');
  });
  reanchor.addEventListener('click', () => {
    if (!reanchor.disabled) void commit(() => api.reanchorVr(), '未能重新固定 HUD。');
  });
  recover.addEventListener('click', () => {
    if (recover.disabled) return;
    void commit(() => api.configureVr({
      mode: current.mode, width: .55, tracking: 'head', x: 0, y: -.35,
      distance: 1.15, yaw: 0, pitch: 0, roll: 0
    }), '未能找回 HUD。');
  });

  function accept(state) {
    if (state?.vr) {
      current = state.vr;
      show(current);
    }
  }
  const unsubscribe = api.onManagerState(state => { accept(state); });
  api.getManagerState().then(state => {
    if (!current) accept(state);
  }).catch(error => {
    if (!current) {
      status.textContent = error.message;
      status.dataset.tone = 'danger';
      status.hidden = false;
    }
  });
  window.addEventListener('pagehide', event => { if (!event.persisted) unsubscribe?.(); });
})();
