# VR 叠加

打开 SimRacingOverlay，在 **显示与连接 → VR 叠加** 中选择输出方式，再点 **应用 VR 设置**。VR 独立于桌面 HUD 开关。启用后，头显会显示当前 HUD 布局的透明画面，靠近桌面屏幕边缘的组件也会完整绘制。可以输入宽度、左右、上下、前后和朝向。VR 内的 HUD 只显示，布局仍在桌面管理器编辑。

- **OpenXR（Pimax 等）** 用于 Windows 64 位 OpenXR 游戏的 Direct3D 11 或 12 会话。用 Pimax Dream Air 时，可以继续使用 Pimax OpenXR。首次启用后重启已经打开的 OpenXR 游戏。未运行 OpenXR 游戏时仅保持极低开销的消费者等待态，不持续抓帧或占用管道带宽；游戏会话启动后自动唤醒渲染并输出至头显。关闭叠加会停止画面并注销 SimRacingOverlay 的 OpenXR 层。
- **SteamVR（OpenVR）** 用于由 SteamVR 显示的游戏。先打开 SteamVR 并连接头显，SimRacingOverlay 以后台方式探测连接（不主动拉起未运行的 SteamVR，未连接时不抓帧），连上后自动唤醒渲染并显示叠加层。SteamVR 自身作为 OpenXR 运行时的游戏也使用这个选项。

## 放置 HUD

- **跟随头显**：HUD 保持在你设定的视野位置，随头显平移和转动。旧配置默认沿用这种方式。
- **固定在 VR 空间**：切换时用头显第一次有效的追踪姿态放置 HUD。转头或移动时，它留在原位置。之后调整位置或角度，仍以固定时的头显姿态为基准。**按当前头显姿态重新固定**会重新取基准，并保留你设置的偏移。
- **找回 HUD**：恢复可见的默认宽度和朝向，并切回跟随头显，让画面回到正前方偏下。

左右向右为正、上下向上为正；前后为正时放在前方，负数可放在身后。身后的 HUD 默认朝向固定时头显所在一侧。宽度以米计，须大于零。位置允许超出视野，角度可按需要微调。

模式、偏移、角度与宽度会保存。空间固定使用运行时提供的物理追踪坐标。新建 OpenXR 会话、SteamVR 叠加重新连接或重开 SimRacingOverlay 后，按当时头显姿态重新建立此基准。OpenXR 若在重居中时提供有效的原点变换，会保留原来的固定位置；如果没有提供有效变换，请重新固定。SteamVR 使用 Standing 追踪空间，若重做房间设定，请重新固定。

若更新时 OpenXR 游戏仍在运行，本局继续使用原来的头随位置范围。正常退出后下次启动游戏即可使用新版位置和固定功能。

## 游戏启动方式

| 游戏 | 选项 | 游戏侧入口 |
| --- | --- | --- |
| iRacing | OpenXR | 在 iRacing 的显示模式中选 OpenXR |
| Assetto Corsa Competizione | SteamVR | 通过 Steam 的 SteamVR 模式启动 |
| Assetto Corsa Rally | OpenXR | 使用已有的 UEVR OpenXR 启动方式 |
| F1 25 | SteamVR | SteamVR 就绪后，使用游戏的 OpenVR 模式 |
| Assetto Corsa EVO | Pimax OpenXR 选 OpenXR；SteamVR OpenXR 选 SteamVR | 在 Steam 游戏库的启动选项中选 OpenXR，Steam 会以 `-vr` 启动 |

AC EVO 的普通启动会进入桌面模式。在 SteamVR Home 点游戏也会启动 OpenXR 版本，游戏仍使用它实际加载的 OpenXR 运行时。使用 Pimax OpenXR 时，可以直接从 Steam 游戏库选择 OpenXR，先退出 SteamVR 再进游戏。

头显显示复用 SimRacingOverlay 当前的游戏或硬件数据接入。进入赛道后，HUD 的遥测来源和组件可用性仍取决于该游戏提供的数据。

OpenXR 使用当前 Windows 用户的 API layer 注册。请以通常的 Windows 权限启动游戏。若游戏使用其它图形 API、忽略用户级 API layer 或达到运行时的叠加层数量上限，游戏仍会继续提交原画面。SteamVR 输出只会出现在 SteamVR 的合成器中。两种输出都沿用你为游戏选好的运行时。

[iRacing 显示模式](https://support.iracing.com/support/solutions/articles/31000164651-sim-graphics-device-selection) · [ACC Steam 页面](https://store.steampowered.com/app/805550/Assetto_Corsa_Competizione/) · [ACR Steam 页面](https://store.steampowered.com/app/3917090/Assetto_Corsa_Rally/) · [F1 25 PC 功能](https://www.ea.com/games/f1/f1-25/news/f1-25-pc-features) · [AC EVO 0.8](https://support.505games.com/support/solutions/articles/150000229709-assetto-corsa-evo-0-8-patch-notes)
