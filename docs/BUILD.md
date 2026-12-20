# Windows 构建

## 原生 WebView2 单文件轻量版（`native-v2`）

需要 Windows 10 / 11 x64、Visual Studio 2022 C++ Build Tools（MSVC x64）、Windows 10/11 SDK、.NET Framework 4.x（系统自带 `csc.exe`）、Python 3.11+（仅使用标准库 `lzma`/`hashlib`/`json`），以及仓内已放置的 `runtime/SharpDX.dll`、`runtime/SharpDX.DirectInput.dll` 与 WebView2/LZMA/VR 头文件。

```cmd
cd /d native-v2
build.bat
```

构建脚本执行全链路源码编译与校验，**不从构建机外部已安装目录复制任何采集组件**：
1. 直接从仓内 `src/*.cs` 现场重新编译 `SimRacingBridge.exe`、`SimRacingHorizonLocalCopy.exe` 与 `OverlayLifecycle.dll`（若本机已装 SimHub 同步编译 `SimRacingOverlay.SimHub.dll`）至 `native-v2\build\staged-runtime\`；`build.bat` 通过 `%~dp0..` 与 `vswhere.exe` 自动探测 MSVC 工具链和最新 Windows SDK，并自动从根 `VERSION` 同步 PE 版本号；
2. 从 `src/vr/Layer.cpp` 编译瘦身版 `SimRacingOpenXR.dll`（静态 `/MT` + Windows UCRT，零外部 VC++ 运行库依赖）；
3. 调用 `native-v2\pack_payload.py` 强制核验 `src/vendor/lixing-components/release.json` SHA-256 摘要，剔除已退出的 5 个历史死脚本（保留 `legacy-chassis-response.js` 与 `assets/telemetry-probe.js`），分别打包完整 LZMA1 载荷 `payload.sro` 与去除方向盘/收款码的体积审计载荷 `payload-nomedia.sro`；
4. 以 `/O1 /Os /GL /GR- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_USE_STD_VECTOR_ALGORITHMS=0 /MT` + 官方 `WebView2LoaderStatic.lib` + `ucrt.lib` + `/OPT:REF /OPT:ICF=10` 编译链接，同时产出：
   - `native-v2\build\SimRacingOverlay.exe`（完整单文件版，约 2.67 MiB）；
   - `native-v2\build\SimRacingOverlay-NoMedia.exe`（去除方向盘和收款码净体积审计版，约 1.04 MiB）。

验证命令：
- 纯 JS 逻辑与算法单测：`node src/test_overlay.js`、`node src/test_adaptive_telemetry.js`、`node src/test_algorithm_improvements.js`、`node --test tests/public-portable.test.js`；
- 隔离离屏单文件集成验收：通过 `--test-mode --port <独立端口> --user-profile <隔离目录> --data-dir <隔离数据> --app-dir <隔离解压目录> --test-info <信息文件>` 在不干扰用户桌面与已运行实例的前提下完成全页功能与交互验收。

---

## 传统 Electron 版与 Setup 安装包构建

需要 Windows 10 / 11 x64、.NET Framework 4.8（系统组件）、PowerShell 5.1、Python（构建可选灯色观察器时）、已安装的 SimHub SDK。

1. 将 SharpDX 4.2.0 的 `SharpDX.dll`、`SharpDX.DirectInput.dll` 放入 `runtime`。
2. 从 Electron 官方发布页下载 `electron-v44.9.0-win32-x64.zip`，用同一发布页的 SHASUMS256.txt 核对，解压到 `runtime/electron`，保留 LICENSE 和 LICENSES.chromium.html。执行步骤 3 的 `tools/build.ps1`（或单独运行 `tools/rebrand-electron.ps1`）会自动将 `runtime/electron/electron.exe` 品牌化为 `runtime/electron/SimRacingOverlay.exe`（存在 `electron_wer.dll` 时联动重命名为 `SimRacingOverlay_wer.dll`），写入 PE 版本信息（`FileDescription`/`ProductName` 为 `SimRacingOverlay`、`CompanyName` 为 `砺行`、版本号取自 `VERSION`）并嵌入 `assets/app.ico` 图标；打包脚本与安装构建器会在产物阶段校验不再包含默认 `electron.exe` 且 PE 描述非 `Electron`。
3. 安装步骤4中的观察器构建依赖后，从当前源码构建桥接、启动器、插件和观察器（不需要观察器时可省略 -BuildObserver）：

```powershell
.\tools\build.ps1 -SimHubPath 'C:\Program Files (x86)\SimHub' -BuildObserver
```

4. 可选灯色观察器：在 Python 3.11 虚拟环境（打包脚本也要求Python 3.11及以上）安装 `frida==17.2.17`、`pyinstaller==6.16.0`。推荐由步骤3统一构建并记录源码与二进制对应关系；单独生成观察器的命令为：

```powershell
python -m PyInstaller --clean --onefile --noconsole --name MozaLedObserver --distpath runtime --workpath build/observer --specpath build --paths src src/led_tap.py
```

5. 便携包的历史集成安装器使用 `PAYLOAD.json` 文件清单；使用 `tools/package.py` 制作便携发行包。清单只涵盖发布文件，不包括个人配置与运行数据。便携包的完整程序源码放入 `source`。正式 Setup 使用下文的应用载荷构建流程，源码由对应 GitHub tag 提供。本机AI规则、交接与运行审计记录（AGENTS、ARCHITECTURE-REVIEW、CODE-REVIEW、UI-DELIVERY/REVIEW/WORKLOG）保留在维护树，不进入便携包及其source副本；公开构建、设计、协议和使用说明继续打包。

可运行 `node --test tests/public-portable.test.js` 检查新接入的纯计算逻辑。硬件协议和游戏数据是否可用仍需在目标电脑核对。

遥测变更的针对性检查：运行 `powershell -NoProfile -File tools/test-telemetry.ps1`，再运行 `node src/test_adaptive_telemetry.js`、`node src/test_assist.js` 和 `node src/test_realtime_response.js`。C# 检查产物仅写入被 Git 忽略的 `build/telemetry-tests`。

渲染与传输变更还需运行 `node src/test_dashboard_cache.js`、`node src/test_paint_opacity.js`、`node src/test_overlay.js`、`node src/test_overlay_stream.js` 和 `node src/test_telemetry_processor.js`。用项目 Electron 执行 `tools/test-renderer.cjs --pixels-only` 核对局部绘制及素材缓存；`--recovery-only` 核对浏览器传输恢复。完成 C# 遥测检查后，`--native-only` 使用无设备的独立测试进程验证原生事件流。基准与证据范围见 `docs/IRACING-PERFORMANCE.md`。

## GitHub 上生成安装包

在 Actions 中运行 **Package Windows release**，从当前提交构建桥接与启动器，再生成安装包并上传到指定草稿 Release。Electron 和 SharpDX 从校验过的基础包恢复；桥接、启动器、SimHub 插件及观察器全部从当前提交重建。SDK 使用 [SimHub 官方发行](https://www.simhubdash.com/download-2/)所链接的 9.13.3 归档并固定 SHA256，在临时 Windows runner 内安装到 build/simhub-sdk；不会修改使用者电脑上的 SimHub。原生复用检查覆盖 `build.ps1` 实际编译的Bridge和Launcher源码，包括 `LifecyclePaths.cs`；仅改实体路径/进程身份工具时同样要求重新构建。修改过的原生 C# 组件在 Windows runner 上重新编译，`native-build.json` 将二进制与实际源码绑定；使用 -SimHubPath / -BuildObserver 时，插件和观察器及其依赖源码也写入同一回执。

打包包含运行时、PNG 轮盘、仪表样式、相对屏幕的布局预设和完整源码。检查针对账号路径、账户标识、密码、密钥与令牌；可分享的样式和配置不会因“个人偏好”被排除。程序使用包内 `runtime/SimRacingLauncher.exe` 启动；安装后日常使用开始菜单入口。具体运行验证遵循当前项目验证触发条件。

## 重新生成 README 展示图

在仓库根目录使用包内 Electron 执行：

```powershell
.\runtime\electron\SimRacingOverlay.exe .\tools\render-readme.cjs
```

生成器在隐藏的离屏窗口中加载实际界面，注入固定随机种子的模拟数值，再由 `OffscreenCanvas.convertToBlob` 导出 `docs/images/overview.png`、`states.png` 和 `flags.png`，不调用截图接口。状态分别触发，展示用数据组合了不同数据源支持的能力；不会连接设备、实时桥接或修改用户布局。生成记录保存在被 Git 忽略的 `build/readme-render`。


1.3.0 的打包脚本会额外生成清单中的 `*.wheel.json` 与相应校验行，上传脚本将这些文件与主包一起上传到同一版本草稿。`wheel-packs/` 中的官方源素材及盘面数据和 `assets/wheel-packs/` 下载缓存均不进入主程序 ZIP；发布前核对包内默认只有原款。Windows界面验收可将独立盘面JSON作为显式输入，参见 [WHEEL-FACES.md](WHEEL-FACES.md)。

当前源码版本以 `VERSION` 为准；提交到分支不会自动发布 Release。云端打包仅由workflow_dispatch指定匹配的草稿Release触发。此构建流程已按源码审查更新，本次源码提交没有运行新的云端打包任务。


## Windows 正式安装版

日常安装使用 `SimRacingOverlay-<版本>-Setup.exe`。构建步骤见 [INSTALL.md](INSTALL.md)：先运行 `tools/build.ps1` 生成 Bridge、Launcher 和预编译生命周期 DLL，再用 `tools/package-app.py` 生成不含用户状态的运行目录，最后由 `tools/build-installer.ps1` 生成自包含 Windows 安装程序。运行版不依赖源码目录、开发工具或临时编译。

开始菜单直接启动带应用图标的 WinExe，并打开管理窗口；已删除重复的 `Start.cmd` 与 `Setup.ps1` 手动入口。主程序保留既有设置、布局与下载盘面。旧 `Install.ps1` 是历史便携包的集成安装入口，不进入新的应用安装载荷；新安装程序不自动修改 OBS 或 SimHub。

需要明确调试源码时，在所选源码工作树显式调用 `Start-Overlay.ps1 -OpenManager`，结束时调用同树 `Stop-Overlay.ps1`。这些脚本也是 Launcher、OBS 和 SimHub 的内部依赖，继续保留；源码研究运行与正式安装的数据各按明确根目录归属，不自动复制或同步。

发布工作流同时生成便携 ZIP 和 Setup EXE；修改工作流并不代表已执行云端构建或发布。


## 更新应用图标

编辑 `assets/app-icon.svg` 后，用本项目已配置的 Electron 运行 `tools/build-app-icon.cjs`，生成包含 16 至 256 像素各档的 `assets/app.ico`。Windows 启动器、安装器和卸载器编译入这份 ICO，任务栏与开始菜单也直接引用它。浏览器图标与管理窗口标题栏读 SVG。

```powershell
.\runtime\electron\SimRacingOverlay.exe .\tools\build-app-icon.cjs
```

图标更新随源码中的 SVG 和 ICO 一起交付。重新构建启动器及安装包后，从正式入口核对管理窗口、任务栏和开始菜单显示一致。
