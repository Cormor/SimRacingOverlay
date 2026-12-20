"use strict";

// The manager and the standalone /setup route share the same device form.
document.getElementById("deviceView").insertAdjacentHTML(
  "beforeend",
  /* HTML */ `
    <div class="device-content" id="deviceContent">
      <section class="lx-surface card" aria-labelledby="connectionTitle">
        <h2 id="connectionTitle">当前输入</h2>
        <p id="devices" class="lx-status" role="status">正在读取设备…</p>
        <dl id="live" class="live-inputs" aria-live="off">
          <div>
            <dt>方向</dt>
            <dd>
              <output id="live-steering" aria-live="off">—</output>
              <span id="source-steering" class="muted"></span>
            </dd>
          </div>
          <div>
            <dt>油门</dt>
            <dd>
              <output id="live-throttle" aria-live="off">—</output>
              <span id="source-throttle" class="muted"></span>
            </dd>
          </div>
          <div>
            <dt>刹车</dt>
            <dd>
              <output id="live-brake" aria-live="off">—</output>
              <span id="source-brake" class="muted"></span>
            </dd>
          </div>
          <div>
            <dt>手刹</dt>
            <dd>
              <output id="live-handbrake" aria-live="off">—</output>
              <span id="source-handbrake" class="muted"></span>
            </dd>
          </div>
        </dl>
      </section>
      <section class="lx-surface card" aria-labelledby="bindingsTitle">
        <h2 id="bindingsTitle">轴绑定</h2>
        <p class="muted" id="learningHelp">
          每次只操作一个轴。转向：转到左右尽头；踏板或手刹：从松开到满行程。若输出方向相反可勾选对应轴的“反向”。同型号设备更换 USB
          口后，请重新确认绑定。
        </p>
        <label class="lx-field steering-range">
          <span>总转向角 · °</span>
          <input
            class="lx-input"
            id="range"
            type="number"
            min="180"
            max="2520"
            step="10"
            value="900"
            aria-describedby="rangeHelp"
          />
          <small id="rangeHelp">与驱动中的角度一致；范围180–2520°。</small>
        </label>
        <div id="axes" aria-describedby="learningHelp"></div>
      </section>
      <section class="lx-surface card advanced-device">
        <button id="legacyToggle" class="lx-disclosure" aria-expanded="false" aria-controls="legacyContent">
          通用按键布局（旧版）
        </button>
        <div id="legacyContent" hidden>
          <p class="muted">旧版通用位置与「方向盘」的按键映射分别保存。</p>
          <div class="row">
            <div id="slotSelect" class="select-holder"></div>
            <button id="learnButton" class="lx-button">学习按键</button>
            <button id="cancelButton" class="lx-button" hidden>取消学习</button>
            <button id="clearButton" class="lx-button">清除此位置</button>
          </div>
          <output id="buttonResult" class="mono"></output>
        </div>
      </section>
      <section class="lx-surface card advanced-device">
        <button id="lightsToggle" class="lx-disclosure" aria-expanded="false" aria-controls="lightsContent">
          MOZA灯色观察
        </button>
        <div id="lightsContent" hidden>
          <button id="led" type="button">启用灯色观察</button>
          <p class="muted">
            读取 Pit House 或 SimHub 的 MOZA 灯色，不控制硬件。其他设备使用软件转速灯效。下次关联启动时生效。
          </p>
        </div>
      </section>
    </div>
    <footer class="lx-submit device-save-bar" id="deviceSaveBar">
      <div class="device-save-state">
        <p id="dirtyState" class="muted" role="status" aria-live="polite" hidden></p>
        <p id="message" class="lx-status" role="status" tabindex="-1" hidden></p>
      </div>
      <button id="retryConfig" class="lx-button" hidden>重试读取设置</button>
      <button id="save" class="lx-button lx-button--primary" disabled>保存设备设置</button>
    </footer>
  `,
);
