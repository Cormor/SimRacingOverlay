# Third-party components

The project license applies only to this project's original code and artwork, not the components below.

- **Electron 44.9.0**: MIT, copyright Electron contributors. See `licenses/Electron-LICENSE`. Binary distribution also includes Chromium and other components; the complete notices are bundled as `runtime/electron/LICENSES.chromium.html` and `runtime/electron/LICENSE`. Official binary integrity is recorded in `licenses/Electron-integrity.txt`.
- **LixingComponents Web 0.3.0**: Offline UI assets in `src/vendor/lixing-components/`. See its `NOTICE.txt` for attribution and `release.json` for the pinned definition and asset SHA-256.
- **SharpDX 4.2.0** (`SharpDX.dll`, `SharpDX.DirectInput.dll`): MIT, copyright Alexandre Mutel and contributors. See `licenses/SharpDX-LICENSE`.
- **Frida 17.2.17** (optional `MozaLedObserver.exe`): wxWindows Library Licence 3.1. See `licenses/Frida-COPYING`. Upstream: https://github.com/frida/frida . Used only to observe already emitted host commands.
- **Python 3.14** (inside the optional standalone observer): Python Software Foundation License, see `licenses/Python-LICENSE`.
- **PyInstaller bootloader**: GPL with an exception allowing distribution of generated executables under other licenses. Upstream license and exception: https://github.com/pyinstaller/pyinstaller/blob/develop/COPYING.txt . See `licenses/PyInstaller-COPYING.txt`.

SimHub, OBS Studio and MOZA Pit House are separately installed software and are not bundled. The distribution includes the shared wheel image and dashboard appearance. Brand names and marks remain the property of their respective owners. The dashboard renderer uses system-font fallbacks and does not require separately installed fonts.

## Windows VR

- OpenXR 构建使用 Khronos OpenXR SDK（Apache-2.0）。Windows 程序的 `runtime/openxr-LICENSE.txt` 包含许可。
- SteamVR 输出包含 Valve OpenVR 的 `openvr_api.dll`（BSD-3-Clause）。Windows 程序的 `runtime/openvr-LICENSE.txt` 包含许可。
