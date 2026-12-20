#pragma once
#include <windows.h>
#include <string>

namespace sro {

struct ExtractedPayload {
    bool ok = false;
    std::wstring appRoot;      // Extracted read-only app payload dir (contains index.html, manager.html, assets/, src/, runtime/SimRacingBridge.exe, etc.)
    std::wstring dataRoot;     // Shared user profile dir (%USERPROFILE%\.lixing\SimRacingOverlay or test override)
    std::string sha256Hex;
    std::string version;
    std::string error;
};

// Extracts embedded LZMS solid archive (RT_RCDATA kResPayload) to app dir and ensures shared profile defaults exist.
ExtractedPayload ExtractAndPreparePayload(
    HMODULE mod,
    int resId,
    const std::wstring& overrideAppDir,
    const std::wstring& overrideDataDir);

}  // namespace sro
