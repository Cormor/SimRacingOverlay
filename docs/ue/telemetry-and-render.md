# 遥测接入与 HUD 渲染模块 UE 规范

## 1. 职责与范围

覆盖 C# Bridge 遥测采集与优先级仲裁、FH6 端口契约与诊断反馈，以及前端 `overlay.js` 的三阶段渲染调度与呈现平滑边界。

## 2. 遥测后端关键约定

1. **源优先级隔离**：维持 `F1 25 UDP > FH6 直收转发 > FH6 旁路 > FH6 常规 UDP > iRacing SDK > ACR 共享内存 > SimHub 备用` 的单源权威选择，不跨源拼接动态字段。
2. **ACR 共享内存短生命周期安全读取与零二次序列化**：
   - `Bridge.ReadPhysics()` 采用短生命周期 `using (MemoryMappedFile.OpenExisting(...))` 读取 `acpmf_physics` 与 `acpmf_static`，并按 `CreateViewAccessor(0, 0, Read)` + `Math.Min(800, Capacity)` 兼容不同映射尺寸；**严禁持久缓存内核共享内存句柄**，避免保活已退出游戏的内核对象、切游戏读孤儿内存或静态字段无锁并发撕裂。
   - `PhysicsTelemetry.Decode()` 直接返回 `Dictionary<string, object>`，消除 `Bridge.Game()` 每帧 `DeserializeObject(Serialize(sample))` 的无谓 CPU 与 GC 开销。
3. **FH6 端口契约与插件共享路径**：
   - [FH6-TELEMETRY.md](../FH6-TELEMETRY.md) 与 `Bridge.cs` 统一 `horizonForwardPort` 说明：默认关闭（`0`），仅当用户在 `settings.json` 中显式配置非零端口（如 `5300`）时额外监听该端口接收本机 Horizon 转发数据。
   - `SimHubPlugin.cs` 与 `SimHubTelemetry.cs` 统一通过共享目录 `%USERPROFILE%\.lixing\SimRacingOverlay\runtime\simhub-telemetry.json` 交换数据（兼容回退旧运行目录）；`Bridge.cs` 静态文件服务与路径解析仅防相对路径穿越，不误拒用户合法的符号链接、目录联接、NTFS 卷挂载点、OneDrive 云文件或 Compact OS WOF 压缩文件；`WatchedFile` 读取冲突采用指数退避重试。
4. **运行时算法模块精简**：
   - 运行时 `module-loader.js` 与单文件打包清单仅加载与打包仍在运行链路中的 10 个核心算法脚本（保留 `legacy-chassis-response.js` 与 SimHub 探针 `assets/telemetry-probe.js`），不再同步加载或打包已退出的 4 个历史算法脚本与 `sampling-clock.js`。

## 3. HUD 渲染与呈现边界

1. **呈现平滑与增量缓存键一致**：
   - 算法输出保持真实物理值与状态；视觉抗抖动（`lateralSlip` 非对称平滑、`frontLateral`/`rearLateral` 与 `slipAngleFront`/`slipAngleRear` `tau=30ms` 轻度平滑）统一收敛在 `overlay.js` 的 `presentationView()`，不污染底层遥测或算法状态。
   - `componentKey()` 对 `frontLateral`/`rearLateral` 必须消费平滑后的 `presented` 值（而非未平滑原始 `assist.lateral`），确保稳定帧间平滑过渡不会半途冻结。
2. **按需渲染调度（消除静止态 RAF 空转且不漏唤醒）**：
   - 保持三阶段解耦（Worker 计算 → 场景准备 → RAF 提交）。
   - `finishScene()` 同时校验场景签名变化与转向角变化（`nextAngle !== displayAngle`），保证空闲休眠后 1 秒回正或遥测/手柄转向都能可靠唤醒重绘。
   - 非 QA 模式下，画面静止且无活跃转向输入时立即停止 144/240Hz RAF 空转（降频至 1Hz `sceneTimer` 保活）；`overlay-refresh` 与 `visibilitychange` 恢复时同步清空 `sceneSignature` 与 `lastPaintSignature` 确保立即重绘；唤醒首帧长间隔不污染 `slowDisplayFrames` 性能统计。
3. **宿主待机电源联动（`power-state` 暂停 / 画布释放 / 热恢复）**：
   - 前端经 `window.desktopOverlay.onPowerState` 接收 `pause` / `release` / `active` 指令：`pause` 立即关闭 `/events` 与 `/steering-events` 双 SSE（使 `SimRacingBridge.exe` 自动进入零连接阻塞休眠）、取消重连/轮询/rAF/场景定时器并中止在途 `fetch`（`finally` 统一复位 `polling` 标志防锁死），所有定时/绘制入口均受 `hostPowerMode === 'active'` 门控防止自我复活。
   - `release` 等待在途 Worker 排空（上限 `600ms`，大于 `400ms` Worker 超时）后，先将主画布 `#overlay` 缩至 `1×1`、全部离屏画布（`roundWheelBitmap`、`wheelLayers`、`vrWheelLayers`、`vrSurface`、`ghost`、`sceneCanvas`）置 `.width = .height = 0` 并同步清空缓存对象引用与 `componentPaint.invalidate()`，随后回发 `ackPowerIdle(seq)`。
   - `active` 恢复时调用 `resetTransportClock()` 清空过期传输时钟锚点，重新建立双 SSE 与按需渲染并在首帧完整重建离屏画布；`vr-capture.js` 与 `ui-host.js` 同步受 `hostPaused` 门控，待机期间停止抓帧与空设备态上报。

## 4. 验收口径

1. `node src/test_overlay.js`、`node src/test_overlay_stream.js`、`node src/test_render_clocks.js`、`node src/test_face_lifecycle.js`、`node src/test_adaptive_telemetry.js`、`node src/test_algorithm_improvements.js` 与 `node --test tests/public-portable.test.js` 全部通过。
2. `Bridge.ReadPhysics()` 无持久静态共享内存句柄残留，静止态无 144/240Hz RAF 空转且转向/回正立即唤醒。
3. 待机进入 `pause` / `release` 后无 SSE 活跃连接与 rAF 空转，热恢复后主画布与方向盘/VR 离屏画布完整重建不出现 0×0 空白。
4. `FH6-TELEMETRY.md` 关于 `horizonForwardPort` 的描述与 `Bridge.cs` 实际默认值完全一致。
