#include "hotkeys.h"
#include "common.h"

#include <map>
#include <set>
#include <vector>

namespace sro {

namespace {

constexpr const char* kShortcutUnavailable = "该组合键已被占用或系统不允许注册，请换一个组合键";
constexpr const char* kWinUnsupported = "全局快捷键不支持 Windows 键，请使用 Ctrl、Alt 或 Shift";

std::vector<std::string> SplitPlus(const std::string& s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t p = s.find('+', start);
        std::string part = (p == std::string::npos) ? s.substr(start) : s.substr(start, p - start);
        while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.erase(part.begin());
        while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) part.pop_back();
        out.push_back(std::move(part));
        if (p == std::string::npos) break;
        start = p + 1;
    }
    return out;
}

}  // namespace

bool HotkeyManager::NormalizeAccelerator(const Json& value, bool& isNull, std::string& normalized, std::string& err) {
    isNull = false;
    normalized.clear();
    if (value.isNull()) { isNull = true; return true; }
    if (!value.isString() || value.s.size() > 100) { err = "请输入有效的组合键"; return false; }

    auto parts = SplitPlus(value.s);
    if (parts.size() < 2) { err = "组合键需要修饰键和一个按键"; return false; }
    for (const auto& p : parts) {
        if (p.empty()) { err = "组合键需要修饰键和一个按键"; return false; }
    }

    static const std::map<std::string, std::string> kModAliases = {
        {"control", "Control"}, {"ctrl", "Control"}, {"commandorcontrol", "Control"}, {"cmdorctrl", "Control"},
        {"alt", "Alt"}, {"option", "Alt"},
        {"shift", "Shift"},
        {"super", "Super"}, {"meta", "Super"}, {"command", "Super"}, {"cmd", "Super"}
    };
    static const std::map<std::string, std::string> kNamed = {
        {"space", "Space"}, {"tab", "Tab"}, {"escape", "Escape"}, {"esc", "Escape"},
        {"enter", "Enter"}, {"return", "Enter"}, {"backspace", "Backspace"}, {"delete", "Delete"},
        {"insert", "Insert"}, {"home", "Home"}, {"end", "End"}, {"pageup", "PageUp"}, {"pagedown", "PageDown"},
        {"up", "Up"}, {"down", "Down"}, {"left", "Left"}, {"right", "Right"},
        {"plus", "Plus"}, {"minus", "-"}, {"equal", "="}, {"comma", ","}, {"period", "."},
        {"slash", "/"}, {"semicolon", ";"}, {"quote", "'"}, {"backslash", "\\"},
        {"bracketleft", "["}, {"bracketright", "]"},
        {"-", "-"}, {"=", "="}, {",", ","}, {".", "."}, {"/", "/"}, {";", ";"}, {"'", "'"}, {"\\", "\\"}, {"[", "["}, {"]", "]"}
    };

    std::set<std::string> mods;
    std::string key;
    for (const auto& part : parts) {
        std::string low = ToLowerAscii(part);
        auto mi = kModAliases.find(low);
        if (mi != kModAliases.end()) {
            if (!mods.insert(mi->second).second) { err = "修饰键不能重复"; return false; }
            continue;
        }
        if (!key.empty()) { err = "组合键只能包含一个普通按键"; return false; }
        if (part.size() == 1 && ((part[0] >= 'a' && part[0] <= 'z') || (part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= '0' && part[0] <= '9'))) {
            key = std::string(1, static_cast<char>(part[0] >= 'a' && part[0] <= 'z' ? part[0] - 'a' + 'A' : part[0]));
        } else if ((low[0] == 'f') && low.size() >= 2 && low.size() <= 3) {
            int fn = std::atoi(low.c_str() + 1);
            if (fn >= 1 && fn <= 24 && ("f" + std::to_string(fn) == low)) {
                key = "F" + std::to_string(fn);
            }
        }
        if (key.empty()) {
            auto ni = kNamed.find(low);
            if (ni != kNamed.end()) key = ni->second;
        }
        if (key.empty()) { err = "不支持这个按键，请使用字母、数字、F1–F24或常用控制键"; return false; }
    }
    if (key.empty() || mods.empty()) { err = "组合键需要修饰键和一个按键"; return false; }
    for (const char* m : {"Control", "Alt", "Shift", "Super"}) {
        if (mods.count(m)) {
            if (!normalized.empty()) normalized.push_back('+');
            normalized += m;
        }
    }
    normalized.push_back('+');
    normalized += key;
    return true;
}

std::string HotkeyManager::CanonicalKey(const std::string& acc) {
    if (acc.size() > 5 && acc.compare(acc.size() - 5, 5, "+Plus") == 0) {
        std::string base = acc.substr(0, acc.size() - 5);
        auto parts = SplitPlus(base);
        std::set<std::string> mods(parts.begin(), parts.end());
        mods.insert("Shift");
        std::string out;
        for (const char* m : {"Control", "Alt", "Shift", "Super"}) {
            if (mods.count(m)) { if (!out.empty()) out.push_back('+'); out += m; }
        }
        return out + "+=";
    }
    return acc;
}

std::string HotkeyManager::DisplayLabel(const std::string& acc) {
    std::string out = acc;
    size_t pos = 0;
    while ((pos = out.find("Control", pos)) != std::string::npos) {
        out.replace(pos, 7, "Ctrl");
        pos += 4;
    }
    return out;
}

bool HotkeyManager::ParseToWin32(const std::string& acc, UINT& mods, UINT& vk) {
    mods = MOD_NOREPEAT;
    vk = 0;
    auto parts = SplitPlus(CanonicalKey(acc));
    if (parts.size() < 2) return false;
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        if (parts[i] == "Control") mods |= MOD_CONTROL;
        else if (parts[i] == "Alt") mods |= MOD_ALT;
        else if (parts[i] == "Shift") mods |= MOD_SHIFT;
        else if (parts[i] == "Super") return false;  // Explicitly rejected per spec
        else return false;
    }
    const std::string& k = parts.back();
    if (k.size() == 1 && ((k[0] >= 'A' && k[0] <= 'Z') || (k[0] >= '0' && k[0] <= '9'))) {
        vk = static_cast<UINT>(k[0]);
        return true;
    }
    if (k.size() >= 2 && k.size() <= 3 && k[0] == 'F') {
        bool allDigits = true;
        for (size_t i = 1; i < k.size(); ++i) if (k[i] < '0' || k[i] > '9') allDigits = false;
        int fn = allDigits ? std::atoi(k.c_str() + 1) : 0;
        if (fn >= 1 && fn <= 24 && ("F" + std::to_string(fn) == k)) { vk = static_cast<UINT>(VK_F1 + fn - 1); return true; }
    }
    static const std::map<std::string, UINT> kVk = {
        {"Space", VK_SPACE}, {"Tab", VK_TAB}, {"Escape", VK_ESCAPE}, {"Enter", VK_RETURN},
        {"Backspace", VK_BACK}, {"Delete", VK_DELETE}, {"Insert", VK_INSERT},
        {"Home", VK_HOME}, {"End", VK_END}, {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT},
        {"Up", VK_UP}, {"Down", VK_DOWN}, {"Left", VK_LEFT}, {"Right", VK_RIGHT},
        {"-", VK_OEM_MINUS}, {"=", VK_OEM_PLUS}, {",", VK_OEM_COMMA}, {".", VK_OEM_PERIOD},
        {"/", VK_OEM_2}, {";", VK_OEM_1}, {"'", VK_OEM_7}, {"\\", VK_OEM_5},
        {"[", VK_OEM_4}, {"]", VK_OEM_6}
    };
    auto it = kVk.find(k);
    if (it != kVk.end()) { vk = it->second; return true; }
    return false;
}

void HotkeyManager::init(HWND hwnd) {
    hwnd_ = hwnd;
}

int HotkeyManager::findIndex(const std::string& id) const {
    for (int i = 0; i < 3; ++i) {
        if (id == bindings_[i].name) return i;
    }
    return -1;
}

bool HotkeyManager::registerNative(int idx, const std::string& acc) {
    UINT mods = 0, vk = 0;
    if (!ParseToWin32(acc, mods, vk)) return false;
    if (!hwnd_) return true;  // Simulated registration in --test-mode (no system hotkey pollution)
    return RegisterHotKey(hwnd_, bindings_[idx].id, mods, vk) != FALSE;
}

void HotkeyManager::unregisterNative(int idx) {
    if (bindings_[idx].registered) {
        if (hwnd_) UnregisterHotKey(hwnd_, bindings_[idx].id);
        bindings_[idx].registered = false;
    }
}

void HotkeyManager::unregisterAll() {
    for (int i = 0; i < 3; ++i) unregisterNative(i);
}

void HotkeyManager::loadFromSettings(const Json& settings) {
    for (int i = 0; i < 3; ++i) {
        auto& b = bindings_[i];
        if (settings.has(b.field)) {
            bool isNull = false;
            std::string norm, err;
            if (NormalizeAccelerator(settings.get(b.field), isNull, norm, err)) {
                b.hasAccelerator = !isNull;
                b.accelerator = isNull ? "" : norm;
            } else {
                b.hasAccelerator = true;
                b.accelerator = b.defaultKey;
            }
        } else {
            b.hasAccelerator = true;
            b.accelerator = b.defaultKey;
        }
    }
    restore(false);
    ready_ = true;
}

void HotkeyManager::syncFromSettings(const Json& oldSettings, const Json& newSettings) {
    if (!ready_) return;
    bool changed = false;
    for (int i = 0; i < 3; ++i) {
        auto& b = bindings_[i];
        if (oldSettings.get(b.field) != newSettings.get(b.field)) {
            bool isNull = false;
            std::string norm, err;
            if (newSettings.has(b.field)) {
                if (!NormalizeAccelerator(newSettings.get(b.field), isNull, norm, err)) continue;
            } else {
                norm = b.defaultKey;
            }
            if (b.hasAccelerator != !isNull || b.accelerator != norm) {
                unregisterNative(i);
                b.hasAccelerator = !isNull;
                b.accelerator = isNull ? "" : norm;
                b.error.clear();
                changed = true;
            }
        }
    }
    if (changed) {
        bool wasRecording = recording_;
        if (recording_) {
            recording_ = false;
            for (int i = 0; i < 3; ++i) bindings_[i].error.clear();
        }
        restore(wasRecording);
    }
}

void HotkeyManager::restore(bool resumingRecording) {
    std::map<std::string, int> assigned;
    for (int i = 0; i < 3; ++i) {
        auto& b = bindings_[i];
        if (!b.hasAccelerator) {
            unregisterNative(i);
            b.error.clear();
            continue;
        }
        if (resumingRecording && !b.registered && !b.error.empty()) continue;
        if (b.accelerator.find("Super") != std::string::npos) {
            b.registered = false;
            b.error = kWinUnsupported;
            continue;
        }
        std::string key = CanonicalKey(b.accelerator);
        auto ci = assigned.find(key);
        if (ci != assigned.end()) {
            b.registered = false;
            b.error = std::string("该组合键已用于「") + bindings_[ci->second].label + "」，请换一个组合键";
            continue;
        }
        assigned[key] = i;
        if (resumingRecording || !b.registered) {
            b.registered = registerNative(i, b.accelerator);
        }
        b.error = b.registered ? "" : kShortcutUnavailable;
    }
}

Json HotkeyManager::setShortcut(
    const std::string& id,
    const Json& value,
    const std::function<bool(const std::string& field, const Json& val, std::string& saveErr)>& persist) {
    int idx = findIndex(id);
    if (idx < 0) {
        Json r = Json::object();
        r["ok"] = false;
        r["error"] = "未知快捷键操作";
        return r;
    }
    auto& b = bindings_[idx];
    bool isNull = false;
    std::string norm, err;
    if (!NormalizeAccelerator(value, isNull, norm, err)) {
        Json r = singleStateJson(idx);
        r["ok"] = false;
        r["error"] = err;
        return r;
    }
    if (!isNull && norm.find("Super") != std::string::npos) {
        Json r = singleStateJson(idx);
        r["ok"] = false;
        r["error"] = kWinUnsupported;
        return r;
    }
    if (!isNull) {
        std::string key = CanonicalKey(norm);
        for (int j = 0; j < 3; ++j) {
            if (j != idx && bindings_[j].hasAccelerator && CanonicalKey(bindings_[j].accelerator) == key) {
                Json r = singleStateJson(idx);
                r["ok"] = false;
                r["error"] = std::string("该组合键已用于「") + bindings_[j].label + "」，请换一个组合键";
                return r;
            }
        }
    }
    if (!isNull && recording_) {
        recording_ = false;
        restore(true);
    }

    bool prevHas = b.hasAccelerator;
    std::string prevAcc = b.accelerator;
    bool prevReg = b.registered;
    bool needReReg = !isNull && !(prevReg && prevHas && CanonicalKey(prevAcc) == CanonicalKey(norm));

    if (needReReg) {
        // Test-register with temporary ID first so failure never drops the existing registered hotkey!
        UINT mods = 0, vk = 0;
        bool parsed = ParseToWin32(norm, mods, vk);
        bool tempOk = parsed && (!hwnd_ || RegisterHotKey(hwnd_, 299, mods, vk) != FALSE);
        if (!tempOk) {
            Json r = singleStateJson(idx);
            r["ok"] = false;
            r["error"] = kShortcutUnavailable;
            return r;
        }
        if (hwnd_) UnregisterHotKey(hwnd_, 299);
        unregisterNative(idx);
        if (!registerNative(idx, norm)) {
            if (prevHas && prevReg) {
                b.registered = registerNative(idx, prevAcc);
                b.error = b.registered ? "" : kShortcutUnavailable;
            }
            Json r = singleStateJson(idx);
            r["ok"] = false;
            r["error"] = kShortcutUnavailable;
            return r;
        }
        b.registered = true;
    }

    std::string saveErr;
    Json saveVal = isNull ? Json(nullptr) : Json(norm);
    if (!persist(b.field, saveVal, saveErr)) {
        if (needReReg) {
            unregisterNative(idx);
            if (prevHas && prevReg) b.registered = registerNative(idx, prevAcc);
        }
        Json r = singleStateJson(idx);
        r["ok"] = false;
        r["error"] = "快捷键保存失败：" + saveErr;
        return r;
    }

    if (isNull) {
        unregisterNative(idx);
        b.hasAccelerator = false;
        b.accelerator.clear();
        b.registered = false;
        b.error.clear();
    } else {
        b.hasAccelerator = true;
        b.accelerator = norm;
        b.registered = true;
        b.error.clear();
        restore(false);
    }

    Json r = singleStateJson(idx);
    r["ok"] = true;
    return r;
}

Json HotkeyManager::setRecording(bool active, bool managerEligible) {
    if (active == recording_) return stateJson();
    if (active) {
        if (!managerEligible) {
            Json r = stateJson();
            r["ok"] = false;
            r["error"] = "管理窗口当前无法录入快捷键";
            return r;
        }
        recording_ = true;
        for (int i = 0; i < 3; ++i) {
            if (bindings_[i].registered) {
                if (hwnd_) UnregisterHotKey(hwnd_, bindings_[i].id);
            }
        }
    } else {
        recording_ = false;
        restore(true);
    }
    return stateJson();
}

Json HotkeyManager::singleStateJson(int idx) const {
    const auto& b = bindings_[idx];
    Json s = Json::object();
    s["ok"] = b.registered;
    s["accelerator"] = b.hasAccelerator ? Json(b.accelerator) : Json(nullptr);
    s["disabled"] = !b.hasAccelerator;
    s["error"] = b.error.empty() ? Json(nullptr) : Json(b.error);
    return s;
}

Json HotkeyManager::stateJson() const {
    Json sc = Json::object();
    for (int i = 0; i < 3; ++i) sc[bindings_[i].name] = singleStateJson(i);
    Json out = Json::object();
    out["ok"] = true;
    out["shortcuts"] = std::move(sc);
    out["recording"] = recording_;
    return out;
}

Json HotkeyManager::legacyLayoutStateJson() const {
    Json out = singleStateJson(0);
    out["recording"] = recording_;
    return out;
}

std::string HotkeyManager::labelFor(int idx) const {
    const auto& b = bindings_[idx];
    return b.hasAccelerator ? DisplayLabel(b.accelerator) : "";
}

std::string HotkeyManager::editTooltip() const {
    const auto& b = bindings_[0];
    if (!b.hasAccelerator) return "";
    return b.registered ? (labelFor(0) + " 编辑") : "编辑快捷键未注册";
}

int HotkeyManager::matchHotkeyId(int hotkeyId) const {
    if (recording_) return -1;
    for (int i = 0; i < 3; ++i) {
        if (bindings_[i].id == hotkeyId && bindings_[i].hasAccelerator && bindings_[i].registered) return i;
    }
    return -1;
}

}  // namespace sro
