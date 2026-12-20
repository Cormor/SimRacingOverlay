# Windows 安装、交付形态与复建

当前项目支持以下 Windows x64 交付形态，二者统一共用当前用户的 `%USERPROFILE%\.lixing\SimRacingOverlay` 配置目录：

1. **原生 WebView2 单文件免安装版（`native-v2`，自 `1.9.x` 起为正式交付形态）**：从 [Releases](https://github.com/Cormor/SimRacingOverlay/releases) 下载 `SimRacingOverlay-1.9.2-x64.exe`（或由仓内 `native-v2\build.bat` 直接从最新源码编译），链接官方 `WebView2LoaderStatic.lib` 与系统 UCRT，免安装即开即用，内嵌 `SimRacingBridge.exe`、`SimRacingHorizonLocalCopy.exe`、`SimRacingOpenXR.dll` 及 `--vr-host` 模式。自 `v1.9.2` 起正式附带 RSA-3072 签名更新清单（`lixing-update-manifest.json` / `.sig`）。
   - **各版本存量用户升级路径**：
     - **`v1.9.2` 及之后（原生单文件版）**：后续新版本可在管理窗「版本与更新」内直接验签、下载并通过 `--self-replace` 原位自动升级。
     - **`v1.9.0` / `v1.9.1`（早期原生单文件原型）**：尚未内置更新器与 `--self-replace`，请先退出旧版，手动下载新单文件覆盖原文件，用户配置自动沿用。
     - **`v1.7.4`–`v1.8.2`（Electron Setup 安装版）**：检查更新时可验签通过并显示 `v1.9.2` 新版本提醒与跨版本日志，但因自 `1.9.x` 起不再发布 217 MiB 传统 `Setup.exe`，应用内 `canSetup` 为 `false`（不提供自动替换）；请按提示手动下载新单文件，先正常退出旧版（可按需在 Windows「已安装的应用」卸载旧 Setup），直接运行新单文件即可自动沿用 `%USERPROFILE%\.lixing\SimRacingOverlay` 全部配置、布局、盘面与组件。
     - **`v1.5.0`–`v1.7.3`（更早 Electron 安装版）**：不支持 schema 2 签名清单，且该区间版本尚未启用 `%USERPROFILE%\.lixing\SimRacingOverlay` 共享配置目录；原生单文件版不会自动迁入旧安装目录配置。如需保留旧设置、布局、盘面与组件，请退出旧版后将旧安装目录内的 `settings.json`、`assets\layout.json`、`assets\wheel-packs\`、`assets\components\`、`runtime\desktop.json` 手动复制到 `%USERPROFILE%\.lixing\SimRacingOverlay\`（或先覆盖安装 `v1.8.2` Setup 完成自动迁移），再运行新单文件。
2. **历史离线 Setup 安装版（Electron，`v1.8.2` 及更早版本）**：历史正式版本的 `SimRacingOverlay-<版本>-Setup.exe` 仍保留在 Releases 供参考，后续版本不再继续构建传统 Setup。

以下为 Setup 安装版与命令行复建细则（以 1.8.1 安装包为例，公开附件以 Releases 为准）。双击 Setup 后选择安装目录并安装；默认位置为当前用户文档目录下的 `AI\Apps\SimRacingOverlay`，无需管理员权限。完成后在开始菜单打开 **SimRacingOverlay**，默认进入管理窗口。安装界面与启动入口均不显示控制台。

日常使用开始菜单和托盘。重复的 `Start.cmd`、`Setup.ps1` 手动入口已移除；升级会删除本安装旧清单已登记的这两个文件。`Start-Overlay.ps1`、`Stop-Overlay.ps1` 是启动器及集成的内部依赖，继续保留。

安装器完全离线，内嵌程序文件、已品牌化的 Electron 运行环境（可执行文件与系统进程名为 `SimRacingOverlay.exe`，嵌入应用版本信息与图标）和卸载器。它在当前用户的 Windows“已安装的应用”中登记 SimRacingOverlay，版本沿用包内 `VERSION`。安装器不修改 OBS 场景、SimHub 插件或第三方设置，也不新增开机启动；已有属于本应用的开机启动项会保留并指向安装目录。

安装或升级先通过应用自身的退出协议保存并关闭桌面叠加层（兼容识别旧版 `runtime/electron/electron.exe` 与新版 `runtime/electron/SimRacingOverlay.exe`），再停止本应用的桥接、观察器与启动监视器。覆盖升级完成后自动清理旧安装中已被替代的 `runtime/electron/electron.exe`（及配套 `electron_wer.dll`）残留。若桌面仍需用户处理未完成编辑，安装会显示实际错误并停止。

### 游戏运行时更新 OpenXR 层

OpenXR 游戏加载 DLL 后会在进程内保留所加载的版本。检查是否能更新安装目录时，使用同卷的 Windows 原子文件替换结果作为依据，并保留可恢复的旧文件。游戏中可见的效果由已加载的层和当前会话使用的画面协议决定。升级既有 OpenXR 会话时，新辅助进程可继续提供旧层支持的头随 HUD。新位置范围和空间固定需要游戏在下次启动时加载新层。安装验收分别记录 Setup 结果、安装文件哈希、游戏实际加载的层和头显观察。

## 用户数据与旧入口迁移

各安装位置和启动方式统一使用当前 Windows 用户的 `%USERPROFILE%\.lixing\SimRacingOverlay`。首次使用此配置目录时，安装或启动入口从旧安装迁入设置、布局、已导入盘面、算法代际、组件及选择、桌面设置、Electron 持久资料、集成设置和暂停标记。目标已有的文件或完整资料目录先用，完整目录一并迁移以保留索引和选择；旧安装数据保留。诊断、进程控制文件及 OpenXR 运行资源仍归本次安装。新安装从 `defaults/` 补齐初始设置。

如果安装目录原来是指向源码的目录联接，安装器会先确认联接实体，停止该实体的运行进程，仅移除联接本身，再创建独立的安装目录并迁移上述数据。源码目录及其内容保留。显式指定的迁移源必须与联接原目标一致。

从 Windows“已安装的应用”卸载时，仅删除安装登记的程序文件、开始菜单入口与属于本目录的开机启动项，保留设置、布局、盘面、桌面配置和诊断记录。保留的用户配置可供日后重新安装读取。卸载不撤销第三方 OBS/SimHub 集成。

## 从已有程序包复建

在 Windows PowerShell 5.1 中执行。构建使用系统 .NET Framework 的 C# 编译器，不下载依赖。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\tools\build-installer.ps1 `
  -Payload 'E:\AI\release\SimRacingOverlay' `
  -OutputPath 'E:\AI\release\SimRacingOverlay-Setup.exe' `
  -ScratchPath 'E:\AI\build-scratch'
```

`-Payload` 接受已解压的应用根目录或 ZIP。ZIP 可直接包含应用文件，也可包含单个顶层应用目录。根目录至少包含 `VERSION`、`defaults/`、应用前端文件、`assets/app.ico`、`tools/Lifecycle.ps1` 以及完整 `runtime/`（包括 `SimRacingLauncher.exe`、`SimRacingBridge.exe`、`OverlayLifecycle.dll`、所需原生依赖和 `electron/`）。目录联接须在准备包时实体化；安装包不包含本机设置、布局、下载盘面、Electron 用户配置、凭据或现场日志。

构建器复制输入文件，在副本中补入当前安装和卸载脚本，生成卸载器，再将文件压缩并嵌入独立 Setup。构建不改变输入包。`-ScratchPath` 省略时使用输出目录旁的 `.installer-build`，每次构建的独立子目录在结束时清理。

## 指定路径与自动安装

```powershell
# 显示安装界面，预填安装路径和迁移来源。
$installRoot = Join-Path $env:USERPROFILE 'Documents\AI\Apps\SimRacingOverlay'
.\SimRacingOverlay-1.8.1-Setup.exe --root $installRoot `
  --migration-source 'C:\work\SimRacingOverlay'

# 自动安装：调用者等待进程结束，退出码 0 表示完成，1 表示失败。
$p = Start-Process .\SimRacingOverlay-1.8.1-Setup.exe -Wait -PassThru `
  -ArgumentList ('--quiet --root "' + $installRoot + '"') `
  -RedirectStandardError .\install-error.txt
$p.ExitCode
```

`tools/Install-App.ps1` 也支持 `-Payload <已解压根目录>`、`-InstallPath` 和 `-MigrationSource`；直接调用时程序包必须已包含构建器生成的 `runtime/SimRacingUninstall.exe`。通常使用独立 Setup 即可。静默调用失败的错误写入标准错误流；界面调用失败时直接显示错误。`--restart` 会在成功安装后通过同一 GUI 启动器重新启动应用；应用内的完整更新入口使用该参数。自动安装可同时指定 `--no-activate`，使管理窗口打开时不主动切换前台焦点。算法 hotfix、本地替换和完整升级后的算法选择规则见 [UPDATES.md](UPDATES.md)。

## 管理窗口启动确认

启动入口等到管理窗口创建、页面加载并确认导航结果后才报告已打开。重复启动复用同一桌面会话；保存失败或设备页拒绝离开时，保留当前编辑并返回具体原因。最近一次开窗请求的标识、动作、结果与错误保存在 `runtime/desktop-status.json` 的 `lastOpenRequest`，用于区分页面加载问题与真实编辑拒绝。

## 启动与安装失败

启动器的最近失败保存在安装目录 `runtime/launcher-state.json`。安装器将最近一次失败的完整错误保存在 `%LOCALAPPDATA%/SimRacingOverlay/installer-last-error.json`，每次失败覆盖前一次，不累计历史。界面显示可操作的中文提示，不直接展示 PowerShell 输出。
