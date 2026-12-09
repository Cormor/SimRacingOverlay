# 版本更新与支持开发模块 UE 规范

> 整合原 [UPDATES.md](../UPDATES.md) 与 [SUPPORT-DEVELOPMENT.md](../SUPPORT-DEVELOPMENT.md) 的管理页交互与安全契约。

## 1. 版本与更新页

1. **官方来源与签名校验**：
   - 固定检查 `Cormor/SimRacingOverlay` 正式 Release；下载或应用前均须验证内置公证书对 `lixing-update-manifest.json` / `.sig` 的签名、仓库/平台/架构、精确资产 URL 与原始字节 SHA-256。
   - **区分安装版与便携单文件版**：仅当运行目录存在 `runtime\installed-app.json` 时按安装版优先选用 `Setup.exe` 并传递实际安装目录 `--root`；便携单文件版优先选用便携单文件资产走 `--self-replace`。`install-state.json` 统一读写于共享配置目录 `%USERPROFILE%\.lixing\SimRacingOverlay\runtime\updates\install-state.json`（兼容兼读旧安装目录回执），避免哈希缓存目录变化丢失回执。
   - **只读目录预检与失败恢复**：便携版退出自替换前先预检当前程序目录写权限，无权限时原地提示不盲目退出；`--self-replace` 替换失败时回写 `phase: "error"` 及明确失败原因并重新拉起原程序，避免永久卡在 `restarting`。
   - **常理化下载超时与非阻塞导入**：HTTPS 下载采用**空闲/断流超时**（持续收到数据不因总时长被掐断），退出时主动中断阻塞读取；本地导入文件对话框运行于独立线程、不阻塞主 UI 线程，且不设人为 240s 死超时。
   - **发行说明展示**：优先按增量 `release.history` 从旧到新展示当前版本至目标版本之间的变更记录；当 `releaseNotes` 为空或缺少目标版本说明时标记 `notesStatus = "unavailable"`。发现新版本（`available`）与升级完成回到 `idle` 时保留并显示状态提示文本。
2. **热更新与本地包**：
   - 支持组件包（`components`，强制校验 `moduleVersion`）、盘面 JSON（`wheel`）及传统算法热更（`hotfix`）；本地导入校验 `.json` 扩展名与脚本非空/无 `\0`/合法 UTF-8（完整语法与执行安全由 WebView2 实装加载与失败自动回滚保障，不手写残缺词法器误杀合法 JS），允许从用户合法符号链接/联接目录读取本地包；应用官方热更前二次复验签名与摘要；恢复默认算法/组件时检查删除与重载结果并清理过时下载缓存。
   - 后台检查/下载任务通过独立共享状态体（`shared_ptr<Impl>`）与 `dispose()` 退出守卫隔离生命周期，杜绝慢网络下载期间退出应用导致析构后悬空访问。

## 2. 支持开发页与全局主题

1. **收款码交互**：
   - 支付宝（`¥5.98`）与微信（`建议 ¥6`）单选切换，同一时间只展示一张；码面（`*-code.png`）与透明标志层（`*-marks.png`）分层叠加，深色默认暗底反色并提供「标准白底扫码」开关，浅色自动隐藏开关并强制白底。
   - 侧栏支持按钮在管理窗隐藏、挂起或系统开启减少动态时暂停流光动画；**深色选中态下心形图标继承按钮前景文字色（`currentColor`）**，保证金底深字清晰可读。
2. **全局深浅主题与表单交互**：
   - 管理页 `<head>` 在首绘前同步读取 `localStorage['sro-ui-theme']`（带 `try/catch`）设置 `data-theme`，消除浅色主题冷启动黑闪白。
   - 包含 `LX.Select` / `createAdaptiveChoice` 或附加 `<small>` 说明文字的字段容器一律使用 `<div class="lx-field">`，禁止使用 `<label class="lx-field">` 导致点击说明文字误弹下拉或只读标签显示手型指针。
   - 最大化按钮移除冗余原生 `title` 属性，统一由 `LX.Tooltip` 提供单层提示。

## 3. 验收口径

- 深色模式下选中「支持开发」侧栏按钮，心形图标与按钮文字同为深色高对比度；支付宝与微信双层图片全部加载完整。
- 表单容器不存在 `label.lx-field` 包裹 `#componentSelect` 或 `#faceSelect`；最大化按钮不出现双层重叠 Tooltip。
