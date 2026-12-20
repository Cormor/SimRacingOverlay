# 当前运行架构

原生 Bridge（`SimRacingBridge.exe`）采集设备和游戏数据，发布不可变快照；每设备 / 轴保留自己的年龄，缺失和有效零值分开。ACR 共享内存通过短生命周期 `using` 视图按实际容量上限安全读取，避免保活已退出游戏的内核对象与并发冲突。浏览器通过遥测时钟请求换算年龄，并消费两路事件流。HUD 是唯一遥测计算与绘制端，管理器通过 `window.opener` 与受信任 IPC 管理 UI 和布局，不另开计算链。

计算会话从首包固定拥有者。Worker 故障后以新样本建立主线程模型；输出携输入上下文和代次，过期或不属于当前会话的结果不提交。模型处理、显示状态准备和绘制时钟分开，并支持静止态按需休眠与转向/场景变化即时唤醒。托盘只消费同一硬件快照，不另行枚举设备。

桌面宿主持有显示选择、管理窗、现场编辑、VR 叠加、FH6 遥测互切、全局快捷键、更新服务和退出生命周期。当前仓库提供两种桌面宿主实现：
- **原生 WebView2 单文件宿主（`native-v2`）**：C++20 无异常单文件可执行程序，通过官方 `WebView2LoaderStatic.lib` 加载系统 WebView2，内嵌 LZMA1 压缩的 Web 与原生运行时载荷（首次启动或版本变化时校验解压，兼容用户合法符号链接/目录联接/卷挂载点），将 VR 辅助进程合并为同可执行文件的 `--vr-host` 模式（纳入主进程 Job 管控、对齐 SteamVR/OpenXR sRGB 预乘 Alpha、仅在真实 OpenXR/SteamVR 消费者活跃时按需抓帧避免空载管道 I/O，OpenXR 图层部署至无哈希稳定目录并启动清理旧死键）；实现 6 态两阶段 WebView2 待机生命周期（无画面与 VR 消费者时立即断流暂停、`3s` 后释放画布并 `TrySuspend`、`60s` 后销毁 WebView2 归零 `msedgewebview2.exe`，`--tray` 启动支持零 WebView2 冷态并由原生 1200ms 轮询维持托盘方向盘图标与 `obs-state.json`）；管理窗口通过 `NewWindowRequested` 保留 `window.opener.OverlayUIHost` 语义，并经本地随机 Token 鉴权 IPC 通信（预加载校验顶层同源并缓存原生网络接口，注册 `add_FrameNavigationStarting` 与 `add_ProcessFailed` 崩溃自愈，支持 `WM_DPICHANGED` 与 `--open-layout` 唤醒）；具备独立可激活托盘属主窗、`WINDOWPLACEMENT` 多屏几何恢复、Bridge 退避自愈监控与退出直编释放 HUD 前台焦点机制；`UpdateService`（空闲断流超时、安装版/便携版分流、非阻塞导入）、`VrManager` 与 `Fh6Manager`（无 UAC 30s 死超时、支持随时取消、基于 Bridge 父进程校验解耦）均通过后台受管线程与独立锁边界隔离 UI 线程。
- **传统 Electron 桌面宿主**：以品牌化后的 `runtime/electron/SimRacingOverlay.exe` 运行（写入应用专属 PE 版本描述与 `assets/app.ico` 图标，不沿用默认 `electron.exe`），兼容既有 Setup 安装包交付链。

配置与资源变化按类别发布；管理窗保存关闭后再处理需要的前端重载。直接编辑的选区、拖动、撤销和保存由管理器拥有，HUD 负责显示与转发输入。最小化暂停编辑而保留恢复快照。各模块详细交互与状态契约见 [docs/ue/README.md](ue/README.md)。

Start-Overlay.ps1、Stop-Overlay.ps1 和 tools/Lifecycle.ps1 共用互斥与安装目录规范化。停止请求绑定当前桌面 PID、会话和截止时间，先保存关闭，再暂停自动拉起与结束本安装服务；生命周期查找同时兼容旧版遗留的 `runtime/electron/electron.exe`，覆盖升级后清理旧版可执行文件及配套 `_wer.dll` 残留。桌面退出使用短 PowerShell 启动器为实际停止脚本创建独立隐藏控制台。OBS 的 Lua 消费共享布局状态；不通过修改废弃编辑配置打开编辑器。

源码、原生构建回执、运行结果分别提供各自证据。共享算法与已有研究准备保留，数据源能力和字段有效性决定可计算内容，不按游戏名称猜测能力。
