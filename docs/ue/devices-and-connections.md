# 设备输入与显示连接模块 UE 规范

> 整合设备输入页与「显示与连接」页（画面与 VR / 游戏遥测 / OBS 与快捷键）的统一模块 UE 契约；专题协议细节见 [VR.md](../VR.md) 与 [FH6-TELEMETRY.md](../FH6-TELEMETRY.md)。

## 1. 设备输入页（DirectInput 轴绑定）

- **实时状态与错误区分**：区分「已检测到设备」「暂无输入设备」与采集异常（`hardware.error` 非空时明确提示「设备状态暂不可用」，不误报无设备）；DirectInput 设备获取失败或轮询中断后采用指数退避持续重试（不设 3 次后永久放弃硬上限），兼容方向盘基座慢上电自检。
- **总转向角**：范围 `180–2520°`，前后端一致校验。
- **轴学习与每轴「反向（Invert）」控制**：
  - 支持方向盘、油门、刹车、手刹独立跨设备绑定；采样要求行程跨度 ≥100，取消采样保留原绑定，采用后标记「待保存」不冒充已写入。
  - 每个轴行提供显式「反向」复选框（参与草稿脏检查与保存），并在当前绑定摘要中明确标注「已反向」，解决方向盘极性相反或踩踏采样初始未松开问题。
- **保存与离页守卫**：保存前校验本机服务 `configToken` 非空（避免服务未就绪发出 `"null"` 触发 403）；存在未保存草稿、正在学习或保存中时拦截离页并滚动聚焦提示。

## 2. 显示器与桌面 HUD

- 显示器下拉支持「自动：鼠标所在显示器」及全部在线显示器（展示分辨率与缩放率）；后端严格校验整数索引，拒绝非整数输入。
- 切换显示器前先落盘当前布局草稿；失败时自动回滚下拉选择并给出错误提示。

## 3. VR 叠加（OpenXR / SteamVR）

- 支持开启/关闭、模式切换（OpenXR / SteamVR）、放置方式（跟随头显 / 固定空间）、位置尺寸与角度调整（角度区以 `LX.Disclosure` 折叠承载）。
- **折叠区校验展开**：VR 开启状态下点击「应用 VR 设置」，若折叠区内的角度输入非法（如空串或非数值），自动展开 `[data-settings-disclosure]` 容器、聚焦错误输入框并弹出原生校验提示。
- **稳定 OpenXR 部署与防死键**：原生宿主将 `SimRacingOpenXR.json` 与 `SimRacingOpenXR.dll` 部署至不含版本哈希的稳定路径（`%LOCALAPPDATA%\Lixing\SimRacingOverlay\openxr\`）；DLL 内容一致时跳过覆写，被运行中 VR 游戏锁定时采用重命名 `.old.<pid>` 热替换，并在启动时清理历史 SRO 哈希目录留下的失效注册表键。SteamVR 与 OpenXR 对齐 sRGB 预乘 Alpha 合成表现。
- **后台无黑屏切换**：原生宿主切换 OpenXR ↔ SteamVR 或重试时，在后台线程严格等待旧 `--vr-host` 进程完全退出后再启动新进程（防止旧进程退出清零新共享内存 `heartbeat` 且不阻塞 UI 线程），且将 `--vr-host` 纳入主进程 Job 统一管控生命周期；暂停期间（如进入布局编辑）校验 `pendingEpoch_` 防止过期心跳续期导致头显残留旧 HUD。
- **真实 VR 消费者按需供帧（消除空载 30 MB/s 管道 I/O）**：
  - `VrManager::demandEpoch()` 仅在存在真实活跃 VR 消费者（`consumerActive_ == true`，对应阶段 `openxr-active` / `openxr-legacy` / `steam-ready` / `steam-submitted`）时返回有效代次；仅启动 `--vr-host` 而无运行中 OpenXR 游戏或未连接 SteamVR 时（`openxr-ready` / `steam-unavailable`），彻底停止前端 30 FPS 640×640 抓帧、`/vr-frame` 管道写入与续租心跳，允许 WebView2 正常进入两阶段待机释放。
  - **OpenXR 消费者信号**：`SimRacingOpenXR.dll` 通过独立共享内存 `Local\SimRacingOverlay.OpenXR.Consumer.v1`（16 字节时间戳租约 `2500ms`）与唤醒事件 `Local\SimRacingOverlay.OpenXR.DemandEvent.v1` 在受支持 D3D11/D3D12 会话创建、`xrEndFrame` 提交及全部会话销毁时无阻塞脉冲；`--vr-host openxr` 经单一聚合状态机按 `openxr-active > openxr-legacy > openxr-ready` 去重上报并在退回空闲时安全清零帧心跳。
  - **SteamVR 后台探测与统一去重**：`--vr-host steamvr` 以 `VRApplication_Background` 独立探测 SteamVR 连接（不依赖预存帧消除循环死锁，也不拉起未运行的 SteamVR），未连接时按 `1500ms` 阻塞等待避免空转，全部状态（含 `SteamOverlayHost` 内部与退出失败）统一经单一去重发射器同步，消费者上下线经 `ApplyAll()` 即时唤醒或收敛 WebView2。

## 4. Forza Horizon 6 遥测接入（直收转发 / 管理员旁路）

- 支持直收转发（Relay，校验 1–65535 整数、收发不同、避开 5200–5300 / 20778 及冲突端口）与管理员旁路采集（Capture）两种互斥方式。
- **常理化 UAC 授权与跨宿主兼容**：
  - 点击启用旁路或互切进入 `authorizing`（等待 Windows 管理员授权）阶段后，**不设人为 30s 墙钟超时**，允许用户任意时间后再确认 UAC；用户取消 UAC（`ERROR_CANCELLED`）立即进入 `denied`，同时管理页在 `authorizing` 状态提供明确的「取消授权」按钮随时中止等待。
  - 旁路助手（`SimRacingHorizonLocalCopy.exe`）不再硬编码 `runtime\electron\SimRacingOverlay.exe`，改为通过 Bridge 父进程关系（`InheritedFromUniqueProcessId` + 启动时间防复用）校验调用宿主并向下兼容旧 Electron 路径，且路径比对均经规范化处理兼容目录联接；数据命名管道放行 `BuiltinAdministrators` 以兼容标准账户跨管理员 UAC 提权；放宽冷启动建链超时并保留具体错误摘要。
- **互切 Handoff 状态机**：
  - 两种配置的写入与互切在后台线程经外层操作锁串行执行（避免 UI 线程阻塞与双向等待死锁），每次读取 `desktop.json` 最新落盘状态防快照过期；
  - 新操作入口先安静中止旧 handoff；互切前持久化 `fh6PendingMode`，崩溃或退出时自动回滚；双开旧配置下若 `capture` 已就绪且端口未变，立即完成互切关闭 `relay` 不再干等超时；
  - 所有等待与采集线程均受管并在 `dispose()` 时安全退出。

## 5. OBS 浏览器源与全局快捷键

- **OBS 与 SimHub 联动**：展示只读本机地址与一键复制（剪贴板不可用时自动选中回退），明确提示「OBS 画面与桌面 HUD 显隐独立」；宿主启动即初始化 `obs-state.json` 非零舞台宽高并登记当前运行入口。`obs-overlay.lua` 优先读取共享目录 `%USERPROFILE%\.lixing\SimRacingOverlay\runtime\obs-state.json` 并优先无窗拉起原生单文件 `SimRacingOverlay.exe --tray` / `--open-layout`（向下兼容旧 `Start-Overlay.ps1`）。
- **全局快捷键**：支持「编辑布局」「显示/隐藏 HUD」「重置 G 峰值」自定义组合键或取消绑定（`null`）；屏蔽 `Win`/`Super` 保留原草稿；录制期间若配置重载须强制重新注册未改动热键，退出录制统一同步托盘提示与前端状态；关闭/退出流程期间忽略热键触发。

## 6. 验收口径

- 设备输入页 4 个轴均可见且可保存「反向」开关；VR 开启态在折叠角度区填非法字符点击应用时自动展开并报错；`obs-state.json` 启动即输出非零舞台宽高。
