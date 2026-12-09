#include "tray_icon.h"
#include "common.h"

#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace sro {

namespace {

constexpr double kStaleMs = 3000.0;
constexpr const char* kR25UltraProduct = "0000346e-0000-0000-0000-504944564944";

bool IsValidGuidLower(const std::string& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < 36; ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else {
            char c = s[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
    }
    return true;
}

std::string CleanGuid(const Json& v) {
    if (!v.isString()) return {};
    std::string s = v.s;
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.pop_back();
    if (s.size() >= 2 && s.front() == '{' && s.back() == '}') s = s.substr(1, s.size() - 2);
    s = ToLowerAscii(std::move(s));
    return IsValidGuidLower(s) ? s : std::string();
}

std::string SafeName(const std::string& v, size_t limit = 160) {
    std::string out;
    out.reserve(std::min(v.size(), limit));
    for (unsigned char c : v) {
        if (out.size() >= limit) break;
        if (c < 0x20 || c == 0x7F) out.push_back(' ');
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

double SegmentDistance(double x, double y, double ax, double ay, double bx, double by) {
    double dx = bx - ax, dy = by - ay;
    double t = std::max(0.0, std::min(1.0, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)));
    return std::hypot(x - ax - t * dx, y - ay - t * dy) - 1.5;
}

double WheelSignedDistance(double x, double y) {
    double r = std::hypot(x - 16.0, y - 16.0);
    double d = std::min(std::abs(r - 12.0) - 1.5, r - 3.0);
    d = std::min(d, SegmentDistance(x, y, 6.0, 12.0, 13.0, 16.0));
    d = std::min(d, SegmentDistance(x, y, 26.0, 12.0, 19.0, 16.0));
    d = std::min(d, SegmentDistance(x, y, 16.0, 19.0, 16.0, 27.0));
    return d;
}

UINT PrimaryMonitorDpi() {
    POINT origin{0, 0};
    HMONITOR hMon = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    UINT dpiX = 96, dpiY = 96;
    if (hMon && SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX > 0) {
        return dpiX;
    }
    return 96;
}

}  // namespace

HICON TrayController::CreateWheelIcon(int size, bool connected, bool updateBadge) {
    if (size < 16) size = 16;
    if (size > 128) size = 128;

    // Exact palette from tray-wheel-icon.js:
    // gray: fg=#D6D6D6, edge=#5B5B5B; gold: fg=#F4D06F, edge=#876400
    const uint8_t fgR = connected ? 0xF4 : 0xD6;
    const uint8_t fgG = connected ? 0xD0 : 0xD6;
    const uint8_t fgB = connected ? 0x6F : 0xD6;
    const uint8_t edR = connected ? 0x87 : 0x5B;
    const uint8_t edG = connected ? 0x64 : 0x5B;
    const uint8_t edB = connected ? 0x00 : 0x5B;

    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = size;
    bi.bV5Height = -size;  // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return nullptr;
    }

    uint8_t* px = static_cast<uint8_t*>(bits);
    std::memset(px, 0, static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
    constexpr int kSamples = 4;
    constexpr int kTotal = kSamples * kSamples;

    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            int alpha = 0, rSum = 0, gSum = 0, bSum = 0;
            for (int sy = 0; sy < kSamples; ++sy) {
                for (int sx = 0; sx < kSamples; ++sx) {
                    double ux = (x + (sx + 0.5) / kSamples) * 32.0 / size;
                    double uy = (y + (sy + 0.5) / kSamples) * 32.0 / size;
                    double d = WheelSignedDistance(ux, uy);
                    if (d > 0.75) continue;
                    ++alpha;
                    if (d <= 0.0) { rSum += fgR; gSum += fgG; bSum += fgB; }
                    else          { rSum += edR; gSum += edG; bSum += edB; }
                }
            }
            uint8_t R = 0, G = 0, B = 0, A = 0;
            if (alpha > 0) {
                R = static_cast<uint8_t>(std::lround(static_cast<double>(rSum) / alpha));
                G = static_cast<uint8_t>(std::lround(static_cast<double>(gSum) / alpha));
                B = static_cast<uint8_t>(std::lround(static_cast<double>(bSum) / alpha));
                A = static_cast<uint8_t>(std::lround(static_cast<double>(alpha) / kTotal * 255.0));
            }
            if (updateBadge) {
                double cx = (x + 0.5) * 32.0 / size;
                double cy = (y + 0.5) * 32.0 / size;
                double bd = std::hypot(cx - 26.0, cy - 6.0);
                if (bd < 5.5) {
                    if (bd < 3.8) { R = 244; G = 208; B = 111; A = 255; }
                    else          { R = 35;  G = 35;  B = 35;  A = 255; }
                }
            }
            // BGRA layout
            size_t at = (static_cast<size_t>(y) * size + x) * 4;
            px[at + 0] = B;
            px[at + 1] = G;
            px[at + 2] = R;
            px[at + 3] = A;
        }
    }

    size_t maskStride = ((static_cast<size_t>(size) + 15) / 16) * 2;
    std::vector<uint8_t> maskBits(maskStride * static_cast<size_t>(size), 0);
    HBITMAP hMask = CreateBitmap(size, size, 1, 1, maskBits.data());
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hMask);
    DeleteObject(hColor);
    return hIcon;
}

TrayController::~TrayController() {
    dispose();
}

void TrayController::init(HWND ownerHwnd, UINT callbackMsg) {
    owner_ = ownerHwnd;
    callbackMsg_ = callbackMsg;
    UINT dpi = PrimaryMonitorDpi();
    int iconSz = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    if (iconSz < 16) iconSz = 32;
    icons_[0] = CreateWheelIcon(iconSz, false, false);
    icons_[1] = CreateWheelIcon(iconSz, false, true);
    icons_[2] = CreateWheelIcon(iconSz, true, false);
    icons_[3] = CreateWheelIcon(iconSz, true, true);

    ZeroMemory(&nid_, sizeof(nid_));
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = owner_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = callbackMsg_;
    nid_.hIcon = icons_[0] ? icons_[0] : LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid_.szTip, L"SimRacingOverlay");
    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    shownIcon_ = 0;
    present();
}

void TrayController::recreateIcon() {
    if (closed_ || !owner_) return;
    UINT dpi = PrimaryMonitorDpi();
    int iconSz = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    if (iconSz < 16) iconSz = 32;
    for (int i = 0; i < 4; ++i) {
        if (icons_[i]) DestroyIcon(icons_[i]);
        icons_[i] = CreateWheelIcon(iconSz, (i >= 2), (i & 1) != 0);
    }
    nid_.hIcon = icons_[0] ? icons_[0] : LoadIconW(nullptr, IDI_APPLICATION);
    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    shownIcon_ = -1;
    lastTooltip_.clear();
    present();
}

void TrayController::dispose() {
    if (closed_) return;
    closed_ = true;
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
    for (int i = 0; i < 4; ++i) {
        if (icons_[i]) { DestroyIcon(icons_[i]); icons_[i] = nullptr; }
    }
    publicStatus_ = Json::object();
    publicStatus_["connected"] = false;
    publicStatus_["reason"] = "托盘已停止";
    publicStatus_["iconEmpty"] = false;
}

bool TrayController::isHealthy(double nowMs) const {
    return hasReport_ && report_.error.empty() &&
           (nowMs - lastMessageAt_ <= kStaleMs) &&
           (nowMs - lastAdvanceAt_ <= kStaleMs);
}

void TrayController::applyIconAndTooltip(bool connected, const std::string& reason, const std::string& name) {
    if (closed_) return;
    int idx = (connected ? 2 : 0) + (updateAvailable_ ? 1 : 0);
    std::string tipUtf8 = "SimRacingOverlay";
    if (!reason.empty()) tipUtf8 += " · " + reason;
    if (updateAvailable_) tipUtf8 += " · 有可用更新";
    if (!tooltipSuffix_.empty()) tipUtf8 += " · " + tooltipSuffix_;
    std::wstring tipW = Utf8ToWide(tipUtf8);
    if (tipW.size() >= ARRAYSIZE(nid_.szTip)) tipW.resize(ARRAYSIZE(nid_.szTip) - 1);

    if (added_ && (shownIcon_ != idx || tipW != lastTooltip_)) {
        shownIcon_ = idx;
        lastTooltip_ = tipW;
        nid_.hIcon = icons_[idx] ? icons_[idx] : nid_.hIcon;
        wcscpy_s(nid_.szTip, tipW.c_str());
        Shell_NotifyIconW(NIM_MODIFY, &nid_);
    }

    Json next = Json::object();
    next["connected"] = connected;
    next["reason"] = reason;
    next["updateAvailable"] = updateAvailable_;
    if (connected && !name.empty()) next["confirmedName"] = name;
    next["iconEmpty"] = false;
    publicStatus_ = std::move(next);
}

void TrayController::present() {
    if (closed_) return;
    if (!hasReport_) { applyIconAndTooltip(false, waitingReason_, ""); return; }
    if (!report_.error.empty()) { applyIconAndTooltip(false, "设备输入异常", ""); return; }
    if (!isHealthy(NowMonotonicMs())) { applyIconAndTooltip(false, "设备状态暂不可用", ""); return; }

    const DeviceRow* wheel = nullptr;
    if (!report_.steeringId.empty()) {
        for (const auto& d : report_.devices) {
            if (d.id == report_.steeringId) { wheel = &d; break; }
        }
    }
    if (!wheel) {
        for (const auto& d : report_.devices) {
            if (d.type == "Driving" || (d.type == "FirstPerson" && d.productId == kR25UltraProduct)) {
                wheel = &d;
                break;
            }
        }
    }
    if (wheel) {
        std::string name = wheel->name.empty() ? "方向盘" : wheel->name;
        applyIconAndTooltip(true, "方向盘已连接 · " + name, name);
    } else {
        applyIconAndTooltip(false, "未检测到方向盘", "");
    }
}

void TrayController::invalidate(const std::string& reason) {
    if (closed_) return;
    hasReport_ = false;
    lastMessageAt_ = -1e18;
    lastAdvanceAt_ = -1e18;
    hasEpoch_ = false;
    lastEpoch_.clear();
    lastSequence_ = -1;
    retiredEpochs_.clear();
    std::string clean = SafeName(reason);
    waitingReason_ = clean.empty() ? "等待设备状态" : clean;
    present();
}

void TrayController::setUpdateAvailable(bool available) {
    updateAvailable_ = available;
    present();
}

void TrayController::setTooltipSuffix(const std::string& suffix) {
    tooltipSuffix_ = SafeName(suffix);
    present();
}

void TrayController::tickWatchdog() {
    present();
}

Json TrayController::getStatus() const {
    return publicStatus_;
}

void TrayController::acceptState(const Json& value) {
    if (closed_) return;
    auto parseSnapshot = [&](Report& out) -> bool {
        if (!value.isObject()) return false;
        const auto& ts = value.get("sourceTimestamp");
        const auto& devs = value.get("devices");
        const auto& hw = value.get("hardware");
        if (!ts.isNumber() || ts.n <= 0 || !devs.isArray() || devs.a.size() > 128 || !hw.isObject()) return false;
        const auto& ep = hw.get("epoch");
        const auto& seq = hw.get("sequence");
        const auto& vms = hw.get("validForMs");
        if (!ep.isString() || ep.s.empty() || ep.s.size() > 128) return false;
        if (!seq.isNumber() || !std::isfinite(seq.n) || seq.n < 0 || seq.n > 9007199254740991.0 || std::floor(seq.n) != seq.n) return false;
        if (!vms.isNumber() || vms.n <= 0) return false;

        out = Report{};
        out.sourceTimestamp = ts.n;
        out.epoch = ep.s;
        out.sequence = static_cast<int64_t>(seq.n);
        out.error = value.get("error").isString() ? value.get("error").s.substr(0, 256) : "";
        for (const auto& row : devs.a) {
            if (!row.isObject()) return false;
            std::string did = CleanGuid(row.get("id"));
            if (did.empty() || !row.get("type").isString()) return false;
            const auto& age = row.get("ageMs");
            if (!age.isNumber() || age.n < 0 || age.n >= vms.n) continue;
            DeviceRow dr;
            dr.id = std::move(did);
            dr.productId = CleanGuid(row.get("productId"));
            dr.name = SafeName(row.get("name").asStr());
            dr.type = row.get("type").s.substr(0, 48);
            out.devices.push_back(std::move(dr));
        }
        const auto& st = hw.get("channels").get("steering");
        if (st.isObject() && st.get("state").asStr() == "valid") {
            out.steeringId = CleanGuid(st.get("deviceId"));
        }
        return true;
    };

    Report next;
    if (!parseSnapshot(next)) {
        hasReport_ = false;
        waitingReason_ = "设备信息暂不可用";
        present();
        return;
    }
    if (retiredEpochs_.count(next.epoch)) return;
    if (hasEpoch_ && next.epoch == lastEpoch_ && next.sequence < lastSequence_) return;

    double now = NowMonotonicMs();
    if (hasEpoch_ && next.epoch == lastEpoch_ && next.sequence == lastSequence_) {
        if (hasReport_) {
            std::vector<DeviceRow> kept;
            for (const auto& d : report_.devices) {
                for (const auto& row : next.devices) {
                    if (row.id == d.id) { kept.push_back(d); break; }
                }
            }
            report_.devices = std::move(kept);
            if (report_.error.empty()) report_.error = next.error;
            if (next.steeringId != report_.steeringId) report_.steeringId.clear();
            lastMessageAt_ = now;
            present();
        }
        return;
    }
    if (hasEpoch_ && next.epoch != lastEpoch_) retiredEpochs_.insert(lastEpoch_);
    hasEpoch_ = true;
    lastEpoch_ = next.epoch;
    lastSequence_ = next.sequence;
    lastMessageAt_ = now;
    lastAdvanceAt_ = now;
    report_ = std::move(next);
    hasReport_ = true;
    present();
}

}  // namespace sro
