# 窗口、托盘与无边框交互模块 UE 规范

> 整合替代原 [WINDOW-INTERACTION.md](../WINDOW-INTERACTION.md)，并同步 `native-v2` 原生 WebView2 宿主的窗口、焦点与托盘行为契约。

## 1. 窗口层级与无边框 8 向缩放

- 管理窗口始终保持普通 Windows 层级（编辑期间亦不强行置顶）；HUD 在普通与虚影态保持置顶鼠标穿透（`WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE`），无变化时不重复刷 `SetWindowPos(HWND_TOPMOST)`。
- **无边框边缘缩放边界**：
  - 宿主同步 `maximized` 与 `resizable` 状态至前端预加载脚本；窗口最大化、不可缩放或处于紧凑直接编辑态时**彻底关闭 8 向边缘缩放**并还原光标。
  - 非最大化可缩放态下，必须显式排除标题栏按钮（含右上角关闭按钮 `#close`）、侧栏展开条及所有交互控件与原生滚动条区域，严禁把点击关闭或拖动滚动条劫持为窗口拉伸。
  - 拖拽/缩放命令通过 `PostMessageW` 异步派发到窗口过程执行，杜绝在消息队列排空函数中同步进入 Win32 模态循环引发重入。

## 2. 键盘焦点与直接编辑切换

- HUD 与管理窗口均处理 `WM_SETFOCUS` 并调用 WebView2 `MoveFocus(PROGRAMMATIC)`，`WM_ACTIVATE` 链向 `DefWindowProcW`。
- 进入全屏直接编辑时同步聚焦 HUD WebView2，确保按 `Esc` 立即退出；**退出直接编辑恢复 `WS_EX_NOACTIVATE` 时，若 HUD 仍占前台，必须主动把前台焦点交还可见管理窗或先前前景窗**，杜绝透明 HUD 抢占游戏键盘输入。
- 离开直接编辑恢复管理窗口几何时，使用完整 `WINDOWPLACEMENT`（`GetWindowPlacement` / `SetWindowPlacement`），避免任务栏位于顶部/左侧或多屏环境下窗口漂移；关闭或退出流程中强制隐藏不闪现最大化。

## 3. 最小化、恢复与关闭退出闭环

- **最小化与恢复**：点击标题栏最小化、任务栏最小化或 `Win+D`（`SIZE_MINIMIZED`）走同一完成流程（先隐藏/最小化再收敛 HUD 减少闪烁，并返回真实成功/拒绝结果）；从最小化恢复时复位挂起态并调用 `ApplyAll()` 恢复 HUD 可见性，防止概览/布局预览永久黑屏。
- **保持最大化**：重新打开或激活已最大化的管理窗使用 `SW_SHOW`（仅最小化态用 `SW_RESTORE`），不强行取消最大化。
- **防死锁关闭与退出承接**：`CloseManager(true)` 在前端未就绪、`OverlayManager.requestClose` 不可用或超时时直接放行关闭不死锁；关闭/最小化进行中（`g_closeBusy`）收到退出请求时记录 `g_quitAfterManager = true`，待当前异步流程结束后自动承接退出，绝不静默丢弃。

## 4. 托盘、多屏 DPI 与运行自愈

- 单击托盘左键（仅 `WM_LBUTTONUP`，不重复响应双击）打开管理窗口；右键菜单使用独立 0×0 可激活隐藏属主窗（无 `WS_EX_NOACTIVATE`）调用 `SetForegroundWindow` + `TrackPopupMenu` + `WM_NULL`，确保点击菜单外部可靠关闭。
- **跨 DPI 与命令行唤醒**：管理窗口与 HUD 均处理 `WM_DPICHANGED`，跨缩放比屏幕拖动时按系统建议矩形调整并同步 WebView2 区域与托盘图标；支持 `--open-layout` 启动参数与单实例唤醒直达布局编辑页。
- **官方 WebView2 静态加载与崩溃自愈**：采用官方 `WebView2LoaderStatic.lib` 加载系统 WebView2（缺失时弹窗支持直接跳转微软官方下载页）；注册 `ICoreWebView2::add_ProcessFailed` 实现渲染/浏览器崩溃自动恢复与 VR 暂停，注册 `add_FrameNavigationStarting` 限制子帧来源；后台监控 `SimRacingBridge.exe` 异常退出并退避自愈重启；盘面列表校验在后台线程配合文件元信息缓存执行，不阻塞 UI 线程。
- **两阶段 WebView2 待机释放与按需唤醒（零常驻占用）**：
  - **阶段一轻度休眠**：当桌面 HUD 隐藏、无可见管理窗且无活跃 VR 消费者时，立即向前端发送 `power-state: pause`（切断双 SSE 与渲染时钟），并在 `3s` 宽限期后触发 `release` 释放全部主/离屏画布、排空在途 Worker，随后置 `put_IsVisible(FALSE)`、`ICoreWebView2_19::put_MemoryUsageTargetLevel(LOW)` 并执行 `ICoreWebView2_3::TrySuspend()`；若 `TrySuspend` 失败或不支持，保持软挂起待机态等待阶段二回收，绝不与活跃态混用。
  - **阶段二深度销毁与冷启动**：连续待机 `60s` 后彻底销毁 HUD WebView2 控制器与环境（经 `ICoreWebView2Environment5::add_BrowserProcessExited` 与浏览器进程句柄等待双保险收口），使系统内本应用的 `msedgewebview2.exe` 进程数归 `0`；`--tray` 启动在无桌面 HUD、管理窗与 VR 消费者需求时直接停留 `Cold` 态（零 `msedgewebview2.exe`），但仍完成 `obs-state.json` 落盘。
  - **原生待机托盘轮询与无缝唤醒**：WebView2 暂停、挂起或销毁期间，由宿主原生每 `1200ms` 经 Bridge `/state` 维持托盘方向盘灰/金状态与提示；用户点击托盘、右键菜单、全局快捷键、二次启动 `--open-layout`、开启桌面 HUD 或接入 VR 消费者时均自动热恢复或冷重建并保留全部待办意图（目标页、布局/盘面变更、G 峰值重置），视觉呈现严格门控于 `Active && !g_hudNavigating && !g_hudPaused`，无白屏闪现；`ResetGPeak` 在待机/冷态不无谓唤醒 WebView2。
- 托盘图标 DPI 始终按主显示器（任务栏所在屏）计算；开机启动状态核验注册表值包含当前可执行文件路径。

## 5. 验收口径

- 点击右上角 `#close` 边缘 2px 内不触发 `e.preventDefault()` 窗口缩放拦截。
- 管理窗最小化再恢复后，概览画布像素非空（不黑屏）；关闭管理窗并退出应用后零残留 `SimRacingOverlay.exe` / `SimRacingBridge.exe` 进程。
- `--tray` 无画面待机及连续待机超过阶段二阈值后，本应用名下 `msedgewebview2.exe` 进程数为 `0`、`obs-state.json` 仍正常落盘、托盘方向盘图标保持实时同步；冷唤醒直达管理窗或开启 HUD 后画面完整可交互、无白屏闪烁。
