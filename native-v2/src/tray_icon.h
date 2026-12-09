#pragma once
#include "json.h"
#include <windows.h>
#include <shellapi.h>

#include <set>
#include <string>
#include <vector>

namespace sro {

// Exact port of tray-wheel-icon.js + desktop-tray.js:
// 4x4 supersampled SDF steering wheel icon (gray/gold + optional gold update badge),
// hardware snapshot freshness watchdog (3s), dynamic tooltip, and full tray menu.
class TrayController {
public:
    struct DeviceRow {
        std::string id;
        std::string productId;
        std::string name;
        std::string type;
    };

    struct Report {
        double sourceTimestamp = 0;
        std::string epoch;
        int64_t sequence = -1;
        std::string error;
        std::vector<DeviceRow> devices;
        std::string steeringId;
    };

    TrayController() = default;
    ~TrayController();

    void init(HWND ownerHwnd, UINT callbackMsg);
    void recreateIcon();
    void dispose();

    void acceptState(const Json& value);
    void invalidate(const std::string& reason = "等待设备状态");
    void setUpdateAvailable(bool available);
    void setTooltipSuffix(const std::string& suffix);
    void tickWatchdog();  // Called every 1000ms
    Json getStatus() const;

    // Create 32-bit ARGB HICON from tray-wheel-icon.js exact geometry.
    static HICON CreateWheelIcon(int size, bool connected, bool updateBadge);

private:
    void present();
    void applyIconAndTooltip(bool connected, const std::string& reason, const std::string& name);
    bool isHealthy(double nowMs) const;

    HWND owner_ = nullptr;
    UINT callbackMsg_ = 0;
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
    bool closed_ = false;

    HICON icons_[4]{};  // 0=gray, 1=grayUpdate, 2=gold, 3=goldUpdate
    int shownIcon_ = -1;
    std::wstring lastTooltip_;

    bool hasReport_ = false;
    Report report_;
    double lastMessageAt_ = -1e18;
    double lastAdvanceAt_ = -1e18;
    std::string lastEpoch_;
    bool hasEpoch_ = false;
    int64_t lastSequence_ = -1;
    std::set<std::string> retiredEpochs_;

    bool updateAvailable_ = false;
    std::string tooltipSuffix_;
    std::string waitingReason_ = "等待设备状态";
    Json publicStatus_ = Json::object();
};

}  // namespace sro
