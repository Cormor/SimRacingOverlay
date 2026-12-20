#pragma once

namespace sro {
// Runs the OpenXR / SteamVR overlay host mode (--vr-host openxr|steamvr) directly inside SimRacingOverlay.exe,
// sharing the single CRT and eliminating the separate 193 KB SimRacingVrHost.exe from the payload.
int RunVrHostMode(const char* mode);
}  // namespace sro
