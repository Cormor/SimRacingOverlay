#pragma once
#include "json.h"
#include <windows.h>

#include <array>
#include <functional>
#include <string>

namespace sro {

// Exact port of desktop-main.js global shortcut manager (layout / visibility / resetGPeak).
class HotkeyManager {
public:
    struct Binding {
        int id = 0;
        const char* name = "";
        const char* field = "";
        const char* label = "";
        const char* defaultKey = "";
        bool hasAccelerator = true;
        std::string accelerator;
        bool registered = false;
        std::string error;
    };

    void init(HWND hwnd);
    void loadFromSettings(const Json& settings);
    void syncFromSettings(const Json& oldSettings, const Json& newSettings);
    void unregisterAll();

    // Normalize Electron-style accelerator string. Returns false and fills err on invalid input.
    // Pass isNull=true to unbind (null).
    static bool NormalizeAccelerator(const Json& value, bool& isNull, std::string& normalized, std::string& err);
    static bool ParseToWin32(const std::string& acc, UINT& mods, UINT& vk);
    static std::string CanonicalKey(const std::string& acc);
    static std::string DisplayLabel(const std::string& acc);

    Json setShortcut(const std::string& id, const Json& value,
                     const std::function<bool(const std::string& field, const Json& val, std::string& saveErr)>& persist);
    Json setRecording(bool active, bool managerEligible);

    Json stateJson() const;
    Json legacyLayoutStateJson() const;
    Json singleStateJson(int idx) const;
    std::string labelFor(int idx) const;
    std::string editTooltip() const;
    bool isRecording() const { return recording_; }

    // Returns action index (0=layout, 1=visibility, 2=resetGPeak) or -1 if ignored
    int matchHotkeyId(int hotkeyId) const;

private:
    int findIndex(const std::string& id) const;
    bool registerNative(int idx, const std::string& acc);
    void unregisterNative(int idx);
    void restore(bool resumingRecording = false);

    HWND hwnd_ = nullptr;
    bool ready_ = false;
    bool recording_ = false;
    std::array<Binding, 3> bindings_{{
        {101, "layout",     "layoutShortcut",     "编辑布局",            "Control+Alt+M", true, "Control+Alt+M", false, ""},
        {102, "visibility", "visibilityShortcut", "显示 / 隐藏桌面 HUD", "Control+Alt+V", true, "Control+Alt+V", false, ""},
        {103, "resetGPeak", "resetGPeakShortcut", "重置本段 G 峰值",     "Control+Alt+G", true, "Control+Alt+G", false, ""},
    }};
};

}  // namespace sro
