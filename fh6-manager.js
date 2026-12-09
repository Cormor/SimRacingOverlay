'use strict';

(() => {
  const api = window.desktopOverlay;
  const find = id => document.getElementById(id);
  const status = find('fh6Status'), error = find('fh6Error');
  const apply = find('fh6Apply'), savePorts = find('fh6SavePorts');
  const listen = find('fh6RelayListenPort'), forward = find('fh6RelayForwardPort');
  const capturePort = find('fh6CapturePort');
  const fieldsByMode = {off: [], relay: [listen, forward], capture: [capturePort]};
  const panels = {off: find('fh6OffSettings'), relay: find('fh6RelaySettings'), capture: find('fh6CaptureSettings')};
  const validPort = port => Number.isInteger(port) && port >= 1 && port <= 65535;
  const isRelay = value => typeof value?.enabled === 'boolean' && validPort(value.listenPort) && validPort(value.forwardPort);
  const isCapture = value => typeof value?.enabled === 'boolean' && validPort(value.port);
  const sameRelay = (a, b) => a?.enabled === b?.enabled && a?.listenPort === b?.listenPort && a?.forwardPort === b?.forwardPort;
  const canonical = {relay: null, capture: null};
  let selected = 'off', runtime = null, captureEvents = 0, busy = false, failure = '';
  let loaded = false, switching = null, completedHandoff = 0;

  const modes = new LixingComponents.Segments(find('fh6Mode'), {
    label: '地平线 6 遥测接入方式',
    onChange: value => {
      selected = value;
      failure = '';
      render();
    }
  });

  const canRetry = {
    relay: phase => phase === 'error',
    capture: phase => ['permission-required', 'denied', 'error'].includes(phase)
  };
  const isReady = {
    relay: phase => ['listening', 'relaying'].includes(phase),
    capture: phase => ['waiting', 'capturing'].includes(phase)
  };
  const relayPhase = () => runtime && sameRelay(runtime, canonical.relay) ? runtime.phase : canonical.relay?.phase;
  const getPhase = mode => mode === 'relay' ? relayPhase() : canonical.capture?.phase;
  const currentMode = () => canonical.relay?.enabled ? 'relay' : canonical.capture?.enabled ? 'capture' : 'off';
  const enabledBoth = () => canonical.relay?.enabled && canonical.capture?.enabled;
  const modePorts = mode => mode === 'relay' ? [canonical.relay.listenPort, canonical.relay.forwardPort] : [canonical.capture.port];
  const hasDraft = mode => fieldsByMode[mode].some((field, index) => field.value.trim() !== String(modePorts(mode)[index]));

  function render() {
    const relay = canonical.relay, capture = canonical.capture;
    const committed = currentMode(), phase = selected === 'off' ? null : getPhase(selected);
    const isCaptureAuthorizing = selected === 'capture' && phase === 'authorizing';
    for (const [mode, panel] of Object.entries(panels)) {
      panel.hidden = mode !== selected;
      for (const field of fieldsByMode[mode]) field.disabled = !loaded || busy || mode === switching || isCaptureAuthorizing;
    }
    for (const button of modes.items) button.disabled = !loaded || busy;
    savePorts.hidden = !loaded || selected === 'off' || canonical[selected].enabled || !hasDraft(selected);
    savePorts.disabled = busy || !!switching;
    apply.disabled = !loaded || busy || (!isCaptureAuthorizing && (selected === switching ||
      selected === committed && !enabledBoth() && !hasDraft(selected) && !canRetry[selected]?.(phase)));
    const labels = {
      starting: selected === 'relay' ? '正在打开接收端口…' : '正在确认旁路采集端口…',
      listening: `UDP ${relay?.listenPort} 已就绪，等待游戏数据。`,
      relaying: `正在从 UDP ${relay?.listenPort} 转发至 ${relay?.forwardPort}。`,
      'permission-required': '旁路采集需要管理员授权。',
      authorizing: '请在 Windows 中确认管理员授权。',
      waiting: `等待发往 UDP ${capture?.port} 的游戏数据。`,
      capturing: `正在采集发往 UDP ${capture?.port} 的数据。`,
      denied: '管理员授权未通过。',
      error: selected === 'relay' ? '直收与转发未就绪。' : '旁路采集未启动或已停止。'
    };
    let message = '已关闭直收与转发及旁路采集。';
    if (!loaded) message = failure ? '' : '正在读取遥测设置…';
    else if (busy) message = '正在应用采集方式…';
    else if (selected === 'off' && committed !== 'off') message = '应用后关闭两种采集方式。';
    else if (selected !== 'off' && canonical[selected].enabled) message = labels[phase] || '正在确认采集状态…';
    else if (selected !== 'off') message = '尚未启用。';
    if (loaded && !busy && switching) {
      if (selected === 'relay' && switching === selected && phase === 'error') message = '正在确认直收端口…';
      message += ' 新方式就绪前保留原接入。';
    } else if (loaded && !busy && enabledBoth()) message += ' 两种方式均已开启；直收优先。';
    const detail = failure || (phase === 'error' && selected !== 'off' && selected !== switching
      ? (selected === 'relay' && sameRelay(runtime, relay) ? runtime : canonical[selected])?.error : '') || '';
    if (status.textContent !== message) status.textContent = message;
    status.hidden = !message;
    status.dataset.tone = isReady[selected]?.(phase) ? 'success' : ['error', 'denied'].includes(phase) ? 'warning' : 'info';
    if (error.textContent !== detail) error.textContent = detail;
    error.hidden = !detail;
    apply.textContent = isCaptureAuthorizing ? '取消等待授权'
      : selected === 'off' ? '关闭地平线 6 专用接入'
      : selected === 'capture' && phase === 'permission-required' ? '授权采集'
      : canRetry[selected]?.(phase) ? '重试采集'
      : selected === committed && !enabledBoth() ? '保存端口' : '应用采集方式';
  }

  function accept(mode, value, resetDraft = false) {
    const valid = mode === 'relay' ? isRelay(value) : isCapture(value);
    if (!valid) return false;
    const keepDraft = canonical[mode] && hasDraft(mode) && !resetDraft;
    canonical[mode] = value;
    if (!keepDraft) fieldsByMode[mode].forEach((field, index) => { field.value = String(modePorts(mode)[index]); });
    return true;
  }

  function readPorts(mode) {
    const inputs = fieldsByMode[mode];
    const values = inputs.map(field => /^[0-9]+$/.test(field.value.trim()) ? Number(field.value) : NaN);
    const invalid = values.findIndex(port => !validPort(port));
    if (invalid >= 0) return invalidPort(inputs[invalid], '请输入 1–65535 的整数端口。');
    if (mode === 'capture') return {port: values[0]};
    const [listenPort, forwardPort] = values;
    if (listenPort >= 5200 && listenPort <= 5300) return invalidPort(listen, '接收端口不能使用游戏的发送端口段（5200–5300）。');
    if (listenPort === forwardPort) return invalidPort(forward, '接收端口和转发端口不能相同。');
    return {listenPort, forwardPort};
  }

  function invalidPort(field, message) {
    failure = message;
    field.setAttribute('aria-invalid', 'true');
    render();
    field.focus();
    return null;
  }

  async function configure(mode, change, resetDraft = false) {
    const seen = captureEvents;
    const reply = await (mode === 'relay' ? api.configureFh6Relay(change) : api.configureFh6Capture(change));
    if (!reply?.ok) throw Error(reply?.error || '未能保存采集设置。');
    if (reply.handoff?.id <= completedHandoff) return;
    if (mode === 'relay' || seen === captureEvents) {
      if (!accept(mode, reply.state, resetDraft)) throw Error('未能确认采集设置。');
      if (mode === 'relay' && (!sameRelay(runtime, canonical.relay) || reply.state.phase === 'starting')) runtime = null;
    } else if (resetDraft) {
      accept(mode, canonical.capture, true);
    }
    if (reply.handoff) switching = reply.handoff.mode;
  }

  function disable(mode) {
    return configure(mode, {...canonical[mode], enabled: false});
  }

  async function run(action) {
    busy = true;
    failure = '';
    render();
    try {
      await action();
    } catch (cause) {
      failure = cause.message || '未能保存采集设置。';
    } finally {
      busy = false;
      render();
    }
  }

  for (const field of [listen, forward, capturePort]) field.addEventListener('input', () => {
    for (const input of fieldsByMode[selected]) input.removeAttribute('aria-invalid');
    failure = '';
    render();
  });
  for (const field of [listen, forward, capturePort]) field.addEventListener('keydown', event => {
    if (event.key === 'Enter' && !event.isComposing && !apply.disabled) {
      event.preventDefault();
      apply.click();
    }
  });
  savePorts.addEventListener('click', () => {
    if (savePorts.hidden || savePorts.disabled) return;
    const target = selected, ports = readPorts(target);
    if (ports) void run(() => configure(target, {enabled: false, ...ports}, true));
  });
  apply.addEventListener('click', async () => {
    if (apply.disabled) return;
    const target = selected;
    if (target === 'capture' && getPhase('capture') === 'authorizing') {
      await run(() => disable('capture'));
      return;
    }
    const ports = target === 'off' ? {} : readPorts(target);
    if (!ports) return;
    await run(async () => {
      if (target === 'off') {
        const results = await Promise.allSettled(['relay', 'capture']
          .filter(mode => canonical[mode].enabled).map(disable));
        const errors = results.filter(result => result.status === 'rejected').map(result => result.reason.message);
        if (errors.length) throw Error(errors.join(' '));
        return;
      }
      const requestAuthorization = target === 'capture' &&
        (!canonical.capture.enabled || canRetry.capture(getPhase('capture')));
      await configure(target, {
        enabled: true, ...ports, replaceOther: true, ...(requestAuthorization ? {requestAuthorization} : {})
      }, true);
    });
  });

  window.Fh6Manager = {
    receiveRelay(value) {
      if (!value && runtime) {
        runtime = null;
        render();
        return;
      }
      if (!isRelay(value)) return;
      if (sameRelay(runtime, value) && runtime.phase === value.phase && runtime.error === value.error) return;
      runtime = value;
      render();
    }
  };

  if (!api?.getFh6Relay || !api?.getFh6Capture || !api?.configureFh6Relay || !api?.configureFh6Capture || !api?.onFh6Capture || !api?.onFh6Handoff) {
    failure = '当前安装不支持管理地平线 6 专用接入。';
    render();
    return;
  }

  const unsubscribe = api.onFh6Capture(value => {
    if (!accept('capture', value)) return;
    captureEvents++;
    render();
  });
  const stopHandoffs = api.onFh6Handoff(({mode, id, error: detail, relay, capture}) => {
    completedHandoff = id;
    switching = null;
    const previous = canonical.relay;
    const phase = sameRelay(previous, relay) ? previous?.phase : relay.enabled ? 'starting' : 'disabled';
    accept('relay', {...relay, phase}, mode !== 'relay' || !detail);
    accept('capture', capture, mode !== 'capture' || !detail);
    if (selected === mode && detail) failure = detail;
    render();
  });
  Promise.all([api.getFh6Relay(), api.getFh6Capture()]).then(([relay, capture]) => {
    if ((!completedHandoff && !accept('relay', relay)) || (!captureEvents && !completedHandoff && !accept('capture', capture)))
      throw Error('未能确认采集设置。');
    switching = relay?.handoff?.id > completedHandoff ? relay.handoff.mode : null;
    loaded = true;
    selected = switching || currentMode();
    render();
    modes.setValue(selected);
  }).catch(() => {
    failure = '无法读取地平线 6 接入设置，请重新打开管理窗口。';
    render();
  });
  window.addEventListener('pagehide', event => { if (!event.persisted) { unsubscribe?.(); stopHandoffs?.(); } });
})();
