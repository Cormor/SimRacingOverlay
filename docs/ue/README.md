# SimRacingOverlay 模块级 UE 规范总索引

本目录是 SimRacingOverlay 全部功能模块需求、用户体验（UE）、交互契约与验收口径的**唯一权威归口目录**。所有模块级维护须遵循“先维护本目录对应文档、再修改实现代码”的门禁。

## 模块 UE 文档清单

| 模块 | 权威文档 | 覆盖范围 |
| --- | --- | --- |
| 1. 概览与布局编辑 | [overview-and-layout.md](overview-and-layout.md) | 概览状态与快捷入口、18 组件画布与列表编辑、拖拽/右下角等比缩放/旋转、全选可移动项、虚影/直接编辑/隐藏三种屏幕参考模式、撤销重做与自动保存 |
| 2. 组件样式管理 | [component-styles.md](component-styles.md) | 18 组件 → 12 逻辑组聚合、2–4 项直观 `LX.Segments` 按钮、计算方式简略/详尽双版说明、组件专属可调参数与左右同输入实时对比预览 |
| 3. 方向盘盘面与按键 | [wheel-and-inputs.md](wheel-and-inputs.md) | 盘面切换/下载防重入、外接圆固定包络预览（转角无缩放抖动）、仪表显示模式与挡位朝向、基于实时按钮事件的按键录入与离页自动取消 |
| 4. 设备输入与显示连接 | [devices-and-connections.md](devices-and-connections.md) | DirectInput 轴学习与每轴「反向」控制、显示器切换、VR 叠加（OpenXR/SteamVR 与角度校验）、FH6 直收/转发/旁路互切与回滚、OBS 地址与全局快捷键 |
| 5. 版本更新与支持开发 | [updates-and-support.md](updates-and-support.md) | 签名清单校验、Setup/热更/本地包边界与 `install-state.json` 闭环、增量发行说明、支持开发双码单显/深浅主题防闪烁与选中态对比度 |
| 6. 窗口、托盘与无边框交互 | [window-and-tray.md](window-and-tray.md) | 无边框 8 向缩放与按钮/滚动条排除、最小化/恢复闭环、`MoveFocus` 与退出直编释放 HUD 前台焦点、多屏 `WINDOWPLACEMENT` 恢复、托盘菜单属主窗与主屏 DPI |
| 7. 核心驾驶算法与指示 | [driving-algorithms.md](driving-algorithms.md) | 横向裕度/踏板响应、推头甩尾迟滞与多档配置、前后轴侧滑角、G 值球高低 G 动态自适应与星芒折面轮廓 |
| 8. 遥测接入与 HUD 渲染 | [telemetry-and-render.md](telemetry-and-render.md) | 遥测源优先级仲裁、ACR 短生命周期共享内存读取与零二次序列化、FH6 端口契约、呈现平滑与按需 RAF 渲染调度 |

## 关联专题设计、协议与运行说明

- **项目级现行说明**：[项目首页](../../README.md) · [安装与交付形态](../INSTALL.md) · [运行架构](../ARCHITECTURE.md) · [构建与验收](../BUILD.md)
- **视觉设计系统与插件协议**：[UI 设计](../UI-DESIGN.md) · [UI 组件](../UI-COMPONENTS.md) · [UI 设计依据](../UI-BASIS.md) · [组件插件契约](../COMPONENT-PLUGINS.md) · [无障碍配色](../COMPONENT-ACCESSIBILITY.md)
- **专项硬件、遥测与基准**：[遥测字段说明](../../TELEMETRY.md) · [VR 兼容范围](../VR.md) · [FH6 接入细节](../FH6-TELEMETRY.md) · [盘面设计与实拍素材](../WHEEL-FACES-DESIGN.md) · [算法基线](../ALGORITHM-BASELINE.md) · [iRacing 与性能记录](../IRACING-PERFORMANCE.md)
