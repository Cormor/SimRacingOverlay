#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <vector>

#include "common.h"
#include "hotkeys.h"
#include "ipc_server.h"
#include "json.h"
#include "layout_math.h"
#include "payload.h"
#include "preload_script.h"
#include "services.h"
#include "tray_icon.h"
#include "vr_host_mode.h"
#include "webview2_loader.h"
#include "win_sync.h"
#include "winhttp_client.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {

using namespace sro;

constexpr wchar_t kHudClass[] = L"LixingSimRacingOverlayHudWnd";
constexpr wchar_t kMgrClass[] = L"LixingSimRacingOverlayMgrWnd";
constexpr wchar_t kTrayOwnerClass[] = L"LixingSimRacingOverlayTrayWnd";
constexpr wchar_t kMutexName[] = L"Local\\Lixing.SimRacingOverlay.SingleInstance";

constexpr UINT WM_TRAYICON = WM_USER + 1;
constexpr UINT WM_SHOW_MGR = WM_USER + 2;
constexpr UINT WM_POST_TASK = WM_USER + 3;
constexpr UINT WM_EXIT_APP = WM_USER + 99;
constexpr UINT WM_APP_START_DRAG = WM_APP + 1;
constexpr UINT WM_APP_START_RESIZE = WM_APP + 2;

constexpr UINT_PTR TIMER_TRAY_WATCHDOG = 1;
constexpr UINT_PTR TIMER_AUTO_DISPLAY = 2;
constexpr UINT_PTR TIMER_HUD_RECOVERY = 3;
constexpr UINT_PTR TIMER_UPDATE_INITIAL = 4;
constexpr UINT_PTR TIMER_UPDATE_PERIODIC = 5;
constexpr UINT_PTR TIMER_ASYNC_GC = 6;
constexpr UINT_PTR TIMER_WHEEL_DEBOUNCE = 7;
constexpr UINT_PTR TIMER_BRIDGE_WATCH = 8;
constexpr UINT_PTR TIMER_IDLE_SUSPEND = 9;
constexpr UINT_PTR TIMER_IDLE_ACK = 10;
constexpr UINT_PTR TIMER_IDLE_DESTROY = 11;
constexpr UINT_PTR TIMER_WV_DESTROY_TIMEOUT = 12;
constexpr UINT_PTR TIMER_WV_WAKE_WATCHDOG = 13;
constexpr UINT_PTR TIMER_WV_CREATE_RETRY = 14;
constexpr UINT_PTR TIMER_MGR_CREATE_TIMEOUT = 15;
constexpr UINT_PTR TIMER_IDLE_TRAY_POLL = 16;

constexpr UINT ID_TRAY_OVERVIEW = 1001;
constexpr UINT ID_TRAY_LAYOUT = 1002;
constexpr UINT ID_TRAY_INPUTS = 1003;
constexpr UINT ID_TRAY_DEVICES = 1004;
constexpr UINT ID_TRAY_UPDATES = 1005;
constexpr UINT ID_TRAY_VISIBILITY = 1006;
constexpr UINT ID_TRAY_RESET_GPEAK = 1007;
constexpr UINT ID_TRAY_STARTUP = 1008;
constexpr UINT ID_TRAY_EXIT = 1009;

constexpr int kResAppIcon = 1;
constexpr int kResPayload = 101;
constexpr int kResReleaseCert = 102;

struct DisplayInfo {
    int index = 1;       // 1-based
    int64_t id = 0;      // HMONITOR cast
    std::string label;
    // Logical DIP bounds & work area (matching Electron screen.getAllDisplays)
    RECT physBounds{};
    RECT physWork{};
    double scaleFactor = 1.0;
    int dipX = 0, dipY = 0, dipW = 1920, dipH = 1080;
    int workX = 0, workY = 0, workW = 1920, workH = 1040;
    HMONITOR hMon = nullptr;
};

struct DirectEditorState {
    bool active = false;
    bool compact = false;
    bool fullScreen = false;
    bool hasToolbar = false;
    RECT toolbarRect{};
};

struct SavedMgrState {
    bool valid = false;
    WINDOWPLACEMENT placement{};
    bool hasPlacement = false;
    RECT normalRect{};  // workspace normal rect (used for height reference)
    bool maximized = false;
    bool resizable = true;
    bool maximizable = true;
    bool visible = true;
};

struct ReferenceState {
    bool active = false;
    bool paused = false;
    std::string mode = "ghost";  // ghost | normal | hidden
};

struct HudPresentation {
    bool visible = false;
    bool windowShown = false;
    int opacity = 0;  // 0 or 255
    bool previewOnly = false;
};

enum class WvState {
    Cold,
    Creating,
    Active,
    Suspending,
    Suspended,
    Destroying
};

const char* WvStateName(WvState s) {
    switch (s) {
        case WvState::Cold: return "cold";
        case WvState::Creating: return "creating";
        case WvState::Active: return "active";
        case WvState::Suspending: return "suspending";
        case WvState::Suspended: return "suspended";
        case WvState::Destroying: return "destroying";
    }
    return "cold";
}

struct PendingWakeIntent {
    bool wantManager = false;
    std::string managerPage = "overview";
    bool activate = true;
    bool pendingResetGPeak = false;
    bool dirtyLayout = false;
    bool needReload = false;
    std::set<std::string> dirtyWheelIds;
};

// ============================================================================
// Global App State (owned by UI thread unless protected by mutex)
// ============================================================================
HINSTANCE g_hInst = nullptr;
DWORD g_uiThreadId = 0;
HWND g_hudWnd = nullptr;
HWND g_mgrWnd = nullptr;
HWND g_trayOwnerWnd = nullptr;
HWND g_prevForegroundBeforeHud = nullptr;
UINT g_wmTaskbarCreated = 0;

bool g_testMode = false;
bool g_testAllowAutoIdle = false;
UINT g_idleSuspendMs = 3000;
UINT g_idleDestroyMs = 60000;
bool g_trayOnly = false;
bool g_noActivate = false;
bool g_openLayout = false;
bool g_initialMgrOpened = false;
std::atomic<bool> g_importDialogOpen{false};
std::atomic<bool> g_bridgeRestarting{false};
int g_bridgeRestartAttempts = 0;
double g_nextBridgeRestartAt = 0.0;
int g_overridePort = 0;
std::wstring g_overrideAppDir;
std::wstring g_overrideDataDir;
std::wstring g_overrideUserProfile;

ExtractedPayload g_payload;
int g_bridgePort = 18764;
std::string g_baseUrl;
std::string g_managerUrl;
std::string g_controlSession;
std::string g_ipcHudToken;
std::string g_ipcMgrToken;

WinLock g_bridgeMu;
HANDLE g_jobObject = nullptr;
HANDLE g_bridgeProc = nullptr;
DWORD g_bridgePid = 0;

ICoreWebView2Environment* g_wvEnv = nullptr;
ICoreWebView2Controller* g_hudCtrl = nullptr;
ICoreWebView2* g_hudWv = nullptr;
ICoreWebView2Controller* g_mgrCtrl = nullptr;
ICoreWebView2* g_mgrWv = nullptr;
WvState g_wvState = WvState::Cold;
bool g_wvNativeSuspended = false;
bool g_trySuspendInFlight = false;
uint64_t g_wvEpoch = 0;
uint64_t g_suspendSeq = 0;
bool g_hudPaused = false;
bool g_hudCtrlVisible = false;
bool g_hudNavigating = false;
bool g_idleSuspendArmed = false;
bool g_idleTrayPollArmed = false;
int g_wvCreateFailures = 0;
double g_nextWvCreateRetryMs = 0.0;
bool g_wvMissingPrompted = false;
bool g_mgrCreating = false;
DWORD g_wvBrowserPid = 0;
std::string g_hudPowerMode = "cold";

ICoreWebView2Environment5* g_retiringEnv = nullptr;
EventRegistrationToken g_retiringExitToken{};
bool g_retiringHasToken = false;
HANDLE g_retiringBrowserProc = nullptr;
HANDLE g_retiringWaitObj = nullptr;
uint64_t g_retiringEpoch = 0;
bool g_wakeAfterDestroy = false;
PendingWakeIntent g_pendingWake;
std::atomic<bool> g_trayPollInFlight{false};
std::atomic<bool> g_vrGateBlocked{true};
std::atomic<bool> g_moduleOpBusy{false};
std::atomic<uint64_t> g_navEpoch{0};
std::atomic<uint64_t> g_navCompletedEpoch{0};
HANDLE g_navDoneEv = nullptr;
HANDLE g_quittingEv = nullptr;
bool g_quitting = false;
bool g_closingManager = false;
bool g_closeBusy = false;
bool g_quitAfterManager = false;
bool g_applying = false;
bool g_applyAgain = false;
bool g_directChanging = false;
bool g_mgrResizable = true;
bool g_mgrMaximizable = true;
bool g_mgrWasMinimized = false;
bool g_minimizingManager = false;
bool g_restoreMgrMaximized = false;
bool g_sceneInputCaptured = false;
bool g_referenceInteracting = false;
bool g_sceneDragging = false;
bool g_referenceGestureActive = false;
bool g_referenceSuppressed = false;
bool g_hudVisibleStyle = false;
bool g_hudWindowShown = false;
bool g_hudPresentationApplied = false;
int g_hudOpacity = 0;
int g_hudRevision = 1;
int g_loadedRevision = -1;
int g_obsRevision = 0;
int g_reloadAttempts = 0;
int g_lastVrDemand = -2;
int64_t g_managerDisplayId = 0;
int64_t g_autoDisplayId = 0;

std::string g_lastSceneKey;
std::string g_lastBoundsKey;
int g_lastPage = -1;
std::string g_lastHudShapeKey;
std::string g_lastManagerState;
std::string g_lastHostState;
std::string g_lastReferenceState;
std::string g_directLayoutKey;
std::string g_observedLayout;
Json g_obsStage = Json::object();
std::set<std::string> g_pendingWheelIds;
std::map<std::string, double> g_recentWheelNotifyMs;

Json g_desktopSettings = Json::object();
ReferenceState g_reference;
DirectEditorState g_directEditor;
SavedMgrState g_directSaved;
std::vector<RECT> g_directRegions;  // logical coords relative to HUD host

TrayController g_tray;
HotkeyManager g_hotkeys;
LocalIpcServer g_ipcServer;
WheelStore g_wheelStore;
ComponentHost g_compHost;
UpdateService g_updateService;
VrManager g_vrManager;
Fh6Manager g_fh6Manager;

HWINEVENTHOOK g_winHooks[3]{};
bool g_hudLayerActive = false;
std::atomic<bool> g_watcherStop{false};
HANDLE g_watcherThread = nullptr;

// UI thread task queue
WinLock g_uiTaskMu;
std::queue<std::function<void()>> g_uiTasks;

// Async JS Promise callback table (UI thread owned)
struct PendingAsyncCall {
    bool isManager = false;
    double deadlineMs = 0;
    std::function<void(bool, Json)> cb;
};
int64_t g_nextAsyncCallId = 1;
std::map<int64_t, PendingAsyncCall> g_asyncCalls;

void UpdateVrGate() {
    bool blocked = g_quitting || g_wvState != WvState::Active || g_hudNavigating || g_hudPaused ||
                   g_directEditor.active || g_reference.active;
    g_vrGateBlocked.store(blocked, std::memory_order_release);
}

void PostUiTask(std::function<void()> fn) {
    {
        WinGuard lk(g_uiTaskMu);
        g_uiTasks.push(std::move(fn));
    }
    if (g_hudWnd) PostMessageW(g_hudWnd, WM_POST_TASK, 0, 0);
}

void DrainUiTasks() {
    while (true) {
        std::function<void()> fn;
        {
            WinGuard lk(g_uiTaskMu);
            if (g_uiTasks.empty()) break;
            fn = std::move(g_uiTasks.front());
            g_uiTasks.pop();
        }
        if (fn) fn();
    }
}

void ReportError(const std::string& msg) {
    if (g_quitting) return;
    if (!g_payload.dataRoot.empty()) {
        WriteTextAtomic(g_payload.dataRoot + L"\\runtime\\desktop-error.txt", msg, true);
    } else if (!g_payload.appRoot.empty()) {
        WriteTextAtomic(g_payload.appRoot + L"\\runtime\\desktop-error.txt", msg, true);
    }
}

// ============================================================================
// Forward declarations
// ============================================================================
void ApplyAll();
void PublishAll();
void OpenManager(const std::string& page, bool activate);
void CloseManager(bool quit);
void MinimizeManager(std::function<void(bool)> onDone = nullptr);
void StopShortcutRecordingAndSync(bool publish = true);
void ShowAndActivateManager();
void FocusHudForDirectEdit();
void ReleaseHudForegroundFocus();
void NotifyWheelResourcesImmediate(const std::string& faceId);
void QueueWheelResourcesChanged(const std::vector<std::string>& ids);
void FlushPendingWheelResources();
void ToggleOverlayVisibility();
void ResetGPeak();
void SendWebEvent(ICoreWebView2* wv, const std::string& eventName, const Json& payload);
void ReplyWebMessage(ICoreWebView2* wv, int64_t id, const Json& data, bool rejected = false, const std::string& err = "");
void ExecJs(ICoreWebView2* wv, const std::string& script, std::function<void(bool, std::string)> cb = nullptr);
void CallJsAsync(bool isManager, ICoreWebView2* wv, const std::string& asyncFnExpr,
                 std::function<void(bool, Json)> cb, DWORD timeoutMs = 8000);
void ResolveAsyncCall(int64_t callId, bool ok, const Json& val);
void CancelAsyncCalls(bool managerOnly);
void GcExpiredAsyncCalls();
void NavigateHud(const std::string& url);
bool HudMessagingReady();
bool HasHudRenderDemand();
bool HasWebViewDemand();
bool NeedNativeTrayPoll();
void SyncNativeTrayPollTimer();
void TrayPollTick();
void ClearMgrCreating(bool triggerApply);
void ResetWvCreateBackoff();
void StartWebViewCreation(bool userInitiated);
void HandleWebViewCreateFailure(uint64_t epoch, HRESULT hr);
void HotWakeWebView();
void PerformNativeSuspend(uint64_t seq);
void BeginDestroyWebView();
void FinishDestroyWebView(uint64_t ep);
void CleanupRetiringWebView();

// ============================================================================
// Multi-display enumeration (Win32 native, zero powershell spawn!)
// ============================================================================
std::vector<DisplayInfo> EnumerateDisplays() {
    std::vector<DisplayInfo> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* out = reinterpret_cast<std::vector<DisplayInfo>*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(hMon, &mi)) return TRUE;
        UINT dpiX = 96, dpiY = 96;
        if (FAILED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) dpiX = 96;
        double scale = static_cast<double>(dpiX) / 96.0;
        DisplayInfo d;
        d.index = static_cast<int>(out->size()) + 1;
        d.id = reinterpret_cast<intptr_t>(hMon);
        d.hMon = hMon;
        d.physBounds = mi.rcMonitor;
        d.physWork = mi.rcWork;
        d.scaleFactor = scale;
        d.dipX = static_cast<int>(std::lround(mi.rcMonitor.left / scale));
        d.dipY = static_cast<int>(std::lround(mi.rcMonitor.top / scale));
        d.dipW = std::max(1, static_cast<int>(std::lround((mi.rcMonitor.right - mi.rcMonitor.left) / scale)));
        d.dipH = std::max(1, static_cast<int>(std::lround((mi.rcMonitor.bottom - mi.rcMonitor.top) / scale)));
        d.workX = static_cast<int>(std::lround(mi.rcWork.left / scale));
        d.workY = static_cast<int>(std::lround(mi.rcWork.top / scale));
        d.workW = std::max(1, static_cast<int>(std::lround((mi.rcWork.right - mi.rcWork.left) / scale)));
        d.workH = std::max(1, static_cast<int>(std::lround((mi.rcWork.bottom - mi.rcWork.top) / scale)));

        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof(dd);
        std::string friendly;
        if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, 0) && dd.DeviceString[0]) {
            friendly = WideToUtf8(dd.DeviceString);
        }
        if (friendly.empty()) friendly = "显示器 " + std::to_string(d.index);
        d.label = friendly;
        out->push_back(std::move(d));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));

    if (list.empty()) {
        DisplayInfo d;
        d.index = 1; d.id = 1; d.label = "显示器 1";
        d.physBounds = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        d.physWork = d.physBounds;
        d.dipW = d.physBounds.right; d.dipH = d.physBounds.bottom;
        d.workW = d.dipW; d.workH = d.dipH;
        list.push_back(d);
    }
    return list;
}

DisplayInfo SelectedDisplay(const std::vector<DisplayInfo>& ds) {
    int monitor = g_desktopSettings.get("monitor").asInt(0);
    if (monitor > 0) {
        size_t idx = static_cast<size_t>(std::min<int>(static_cast<int>(ds.size()) - 1, monitor - 1));
        return ds[idx];
    }
    if (g_mgrWnd && IsWindow(g_mgrWnd) && g_managerDisplayId != 0) {
        for (const auto& d : ds) if (d.id == g_managerDisplayId) return d;
    }
    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    for (const auto& d : ds) if (d.hMon == hMon) return d;
    return ds[0];
}

// ============================================================================
// Desktop settings & Layout persistence
// ============================================================================
std::wstring DesktopConfigPath() {
    return g_payload.dataRoot + L"\\runtime\\desktop.json";
}

std::wstring LayoutFilePath() {
    return g_payload.dataRoot + L"\\assets\\layout.json";
}

bool StoreDesktopSettings(const Json& next) {
    if (!WriteTextAtomic(DesktopConfigPath(), next.dump(2), true)) return false;
    g_desktopSettings = next;
    return true;
}

void ReadDesktopSettings() {
    std::string text;
    if (!ReadFileText(DesktopConfigPath(), text, 1024 * 1024)) {
        if (!g_desktopSettings.isObject() || g_desktopSettings.o.empty()) {
            g_desktopSettings = Json::object();
            g_desktopSettings["visible"] = true;
            g_desktopSettings["width"] = 600;
            g_desktopSettings["x"] = -1;
            g_desktopSettings["y"] = -1;
            g_desktopSettings["monitor"] = 0;
            g_desktopSettings["page"] = 1;
        }
        return;
    }
    Json next;
    if (!JsonParser::parse(text, next) || !next.isObject()) return;
    if (next == g_desktopSettings) return;
    Json prev = g_desktopSettings;
    g_desktopSettings = std::move(next);
    g_hotkeys.syncFromSettings(prev, g_desktopSettings);
    g_tray.setTooltipSuffix(g_hotkeys.editTooltip());
    g_vrManager.configure(g_desktopSettings.get("vr"));
    if (VrManager::NormalizeVr(g_desktopSettings.get("vr")).get("mode").asStr() == "openxr" && g_vrManager.isInstalled()) {
        std::string ign;
        g_vrManager.registerOpenXr(true, ign);
    }
    ApplyAll();
}

Json ComputeDesktopScene(const Json& s, const DisplayInfo& d) {
    double rawW = s.get("width").isNumber() ? s.get("width").n : 600.0;
    double width = std::max(1.0, std::min({1600.0, std::round(rawW), static_cast<double>(d.dipW), std::floor(d.dipH / 0.85)}));
    Json scene;
    const auto& pl = s.get("placement");
    if (pl.isObject() && pl.get("mode").asStr() == "relative") {
        scene = ComputeScreenStage(static_cast<double>(d.dipW), static_cast<double>(d.dipH), pl);
    } else {
        scene = Json::object();
        scene["width"] = d.dipW;
        scene["height"] = d.dipH;
        double sx = s.get("x").isNumber() ? s.get("x").n : -1.0;
        double sy = s.get("y").isNumber() ? s.get("y").n : -1.0;
        scene["originX"] = (sx != -1.0) ? sx : (d.dipW - width - 24.0);
        scene["originY"] = (sy != -1.0) ? sy : (d.dipH - std::round(width * 0.85) - 24.0);
        scene["scale"] = width / 1000.0;
    }
    int pw = d.physBounds.right - d.physBounds.left;
    int ph = d.physBounds.bottom - d.physBounds.top;
    scene["pixelWidth"] = pw;
    scene["pixelHeight"] = ph;
    scene["monitorPixelWidth"] = pw;
    scene["monitorPixelHeight"] = ph;
    return scene;
}

void PublishObsState() {
    if (g_quitting || (g_hudWv && g_hudNavigating)) return;
    int w = g_obsStage.get("monitorPixelWidth").asInt(0);
    int h = g_obsStage.get("monitorPixelHeight").asInt(0);
    Json obs = Json::object();
    obs["port"] = g_bridgePort;
    obs["width"] = w > 0 ? w : 0;
    obs["height"] = h > 0 ? h : 0;
    obs["revision"] = g_controlSession + "-" + std::to_string(g_obsRevision);
    std::string dumped = obs.dump();
    if (!g_payload.dataRoot.empty()) {
        WriteTextAtomic(g_payload.dataRoot + L"\\runtime\\obs-state.json", dumped, true);
    }
    if (!g_payload.appRoot.empty() && g_payload.appRoot != g_payload.dataRoot) {
        WriteTextAtomic(g_payload.appRoot + L"\\runtime\\obs-state.json", dumped, false);
    }
}

void SaveSceneToLayout(const Json& scene) {
    std::string text;
    if (!ReadFileText(LayoutFilePath(), text, 4u * 1024u * 1024u)) return;
    Json old;
    if (!JsonParser::parse(text, old) || !old.isObject()) return;
    if (old.get("stage") == scene) {
        if (g_obsStage.get("monitorPixelWidth").asInt(0) <= 0) {
            g_obsStage = scene;
            PublishObsState();
        }
        return;
    }
    old["stage"] = scene;
    Json cleaned = CleanLayout(old);
    if (WriteTextAtomic(LayoutFilePath(), cleaned.dump(2), true)) {
        g_obsStage = cleaned.get("stage").isObject() ? cleaned.get("stage") : scene;
        PublishObsState();
    }
}

Json WriteLayoutFromRenderer(const Json& input) {
    auto ds = EnumerateDisplays();
    auto d = SelectedDisplay(ds);
    Json merged = input.isObject() ? input : Json::object();
    merged["stage"] = ComputeDesktopScene(g_desktopSettings, d);
    Json cleaned = CleanLayout(merged);
    if (!WriteTextAtomic(LayoutFilePath(), cleaned.dump(2), true)) {
        Json r = Json::object(); r["ok"] = false; r["error"] = "无法写入布局文件"; return r;
    }
    Json r = Json::object(); r["ok"] = true; return r;
}

void PublishLayoutChange() {
    std::string contents;
    if (!ReadFileText(LayoutFilePath(), contents, 4u * 1024u * 1024u)) return;
    if (contents == g_observedLayout) return;
    Json parsed;
    if (!JsonParser::parse(contents, parsed) || !parsed.isObject()) return;
    g_observedLayout = std::move(contents);
    g_obsStage = parsed.get("stage").isObject() ? parsed.get("stage") : Json::object();
    PublishObsState();
    if (HudMessagingReady()) {
        SendWebEvent(g_hudWv, "layout-change", Json(true));
    } else if (g_wvState != WvState::Cold && g_wvState != WvState::Destroying) {
        g_pendingWake.dirtyLayout = true;
    }
}

// ============================================================================
// Startup Registry (HKCU Run)
// ============================================================================
bool IsStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    wchar_t val[1024]{};
    DWORD type = 0;
    DWORD cb = sizeof(val) - sizeof(wchar_t);
    LONG rc = RegQueryValueExW(hKey, L"SimRacingOverlay", nullptr, &type, reinterpret_cast<BYTE*>(val), &cb);
    RegCloseKey(hKey);
    if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return false;
    std::wstring regVal = ToLowerWide(std::wstring(val));
    std::wstring selfExe = ToLowerWide(GetSelfExePath());
    if (selfExe.empty()) return false;
    return regVal.find(selfExe) != std::wstring::npos;
}

void SetStartupEnabled(bool enable) {
    if (g_testMode) return;
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
    if (enable) {
        std::wstring cmd = L"\"" + GetSelfExePath() + L"\" --tray";
        RegSetValueExW(hKey, L"SimRacingOverlay", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hKey, L"SimRacingOverlay");
    }
    RegCloseKey(hKey);
}

// ============================================================================
// Direct Editor Geometry & HUD Shape Hole-Punching (exact port of desktop-main.js)
// ============================================================================
bool IsMgrAlive() { return g_mgrWnd && IsWindow(g_mgrWnd); }
bool IsMgrVisible() { return IsMgrAlive() && IsWindowVisible(g_mgrWnd) != FALSE; }
bool IsMgrMinimized() { return IsMgrAlive() && IsIconic(g_mgrWnd) != FALSE; }
bool IsMgrMaximized() { return IsMgrAlive() && IsZoomed(g_mgrWnd) != FALSE; }
bool IsMgrFocused() {
    if (!IsMgrAlive()) return false;
    HWND fg = GetForegroundWindow();
    return fg == g_mgrWnd || (fg && IsChild(g_mgrWnd, fg));
}

bool DirectRequested() {
    return !g_quitting && !g_hudNavigating && !g_closingManager &&
           IsMgrAlive() && !IsMgrMinimized() &&
           g_reference.active && !g_reference.paused && !g_referenceSuppressed &&
           g_reference.mode == "normal";
}

bool SceneInteractive() {
    return DirectRequested() && !g_closeBusy;
}

Json ManagerBoundsDip(const DisplayInfo& d) {
    if (!g_hudWnd || !IsMgrVisible() || IsMgrMinimized()) return Json(nullptr);
    RECT mr{}, hr{};
    GetWindowRect(g_mgrWnd, &mr);
    GetWindowRect(g_hudWnd, &hr);
    Json b = Json::object();
    b["x"] = std::round((mr.left - hr.left) / d.scaleFactor);
    b["y"] = std::round((mr.top - hr.top) / d.scaleFactor);
    b["width"] = std::round((mr.right - mr.left) / d.scaleFactor);
    b["height"] = std::round((mr.bottom - mr.top) / d.scaleFactor);
    return b;
}

bool FindDirectSpace(const DisplayInfo& d, int width, int height, const RECT* preferred, RECT& outRect) {
    int aLeft = std::max(0, d.workX - d.dipX) + 12;
    int aTop = std::max(0, d.workY - d.dipY) + 12;
    int aRight = std::min(d.dipW, d.workX + d.workW - d.dipX) - 12;
    int aBottom = std::min(d.dipH, d.workY + d.workH - d.dipY) - 12;
    if (width > aRight - aLeft || height > aBottom - aTop) return false;

    std::vector<RECT> obs;
    obs.reserve(g_directRegions.size());
    for (const auto& r : g_directRegions) {
        obs.push_back({r.left - 12, r.top - 12, r.right + 12, r.bottom + 12});
    }
    auto isClear = [&](int x, int y, int w, int h) {
        if (x < aLeft || y < aTop || x + w > aRight || y + h > aBottom) return false;
        for (const auto& o : obs) {
            if (x < o.right && x + w > o.left && y < o.bottom && y + h > o.top) return false;
        }
        return true;
    };
    if (preferred && (preferred->right - preferred->left) == width &&
        (preferred->bottom - preferred->top) >= height &&
        isClear(preferred->left, preferred->top, width, height)) {
        outRect = {preferred->left, preferred->top, preferred->left + width, preferred->top + height};
        return true;
    }

    std::set<int> xsSet;
    xsSet.insert(aLeft);
    xsSet.insert(aRight - width);
    for (const auto& o : obs) xsSet.insert(o.right);

    bool found = false;
    int bestScore = 0x7FFFFFFF;
    RECT best{};
    for (int x : xsSet) {
        if (x < aLeft || x + width > aRight) continue;
        std::vector<RECT> ivs;
        for (const auto& o : obs) {
            if (x < o.right && x + width > o.left) ivs.push_back(o);
        }
        std::sort(ivs.begin(), ivs.end(), [](const RECT& a, const RECT& b) { return a.top < b.top; });
        ivs.push_back({0, aBottom, 0, aBottom});
        int y = aTop;
        for (const auto& o : ivs) {
            if (y + height <= std::min<int>(o.top, aBottom)) {
                int dist = std::abs(aRight - width - x) + std::abs(aTop - y);
                if (isClear(x, y, width, height) && dist < bestScore) {
                    bestScore = dist;
                    best = {x, y, x + width, y + height};
                    found = true;
                }
                break;
            }
            y = std::max<int>(y, o.bottom);
            if (y + height > aBottom) break;
        }
    }
    if (found) outRect = best;
    return found;
}

RECT ExpandDirectHeight(const DisplayInfo& d, const RECT& rect) {
    int bottomLimit = std::min(d.dipH, d.workY + d.workH - d.dipY) - 12;
    int savedH = static_cast<int>(std::lround((g_directSaved.normalRect.bottom - g_directSaved.normalRect.top) / d.scaleFactor));
    int rectH = rect.bottom - rect.top;
    int bottom = static_cast<int>(rect.top) + std::max(rectH, std::min({savedH, 960, bottomLimit - static_cast<int>(rect.top)}));
    for (const auto& r : g_directRegions) {
        int left = r.left - 12, right = r.right + 12, top = r.top - 12;
        if (rect.left < right && rect.right > left && top >= rect.bottom) {
            bottom = std::min(bottom, top);
        }
    }
    RECT out = rect;
    out.bottom = rect.top + std::max(rectH, bottom - static_cast<int>(rect.top));
    return out;
}

void CommitHudShape(const DisplayInfo& d) {
    if (!g_hudWnd || !IsWindow(g_hudWnd) || g_quitting || g_testMode) return;
    bool direct = DirectRequested();
    RECT host{};
    GetWindowRect(g_hudWnd, &host);
    int hostW = host.right - host.left;
    int hostH = host.bottom - host.top;

    std::string key = std::to_string(hostW) + "x" + std::to_string(hostH) + "@" + std::to_string(static_cast<int>(std::lround(d.scaleFactor * 100))) + ":full";
    RECT hole{};
    bool hasHole = false;
    if (direct && IsMgrVisible() && !IsMgrMinimized()) {
        RECT panel{};
        GetWindowRect(g_mgrWnd, &panel);
        int left = std::max<int>(0, std::max<int>(panel.left, d.physWork.left) - host.left);
        int top = std::max<int>(0, std::max<int>(panel.top, d.physWork.top) - host.top);
        int right = std::min<int>(hostW, std::min<int>(panel.right, d.physWork.right) - host.left);
        int bottom = std::min<int>(hostH, std::min<int>(panel.bottom, d.physWork.bottom) - host.top);
        if (left < right && top < bottom) {
            hasHole = true;
            hole = {left, top, right, bottom};
            key = std::to_string(hostW) + "x" + std::to_string(hostH) + "@" + std::to_string(static_cast<int>(std::lround(d.scaleFactor * 100))) + ":" +
                  std::to_string(left) + "," + std::to_string(top) + "," + std::to_string(right) + "," + std::to_string(bottom);
        }
    }
    if (key == g_lastHudShapeKey) return;
    g_lastHudShapeKey = key;
    if (!hasHole) {
        SetWindowRgn(g_hudWnd, nullptr, TRUE);
    } else {
        HRGN fullRgn = CreateRectRgn(0, 0, hostW, hostH);
        HRGN holeRgn = CreateRectRgn(hole.left, hole.top, hole.right, hole.bottom);
        CombineRgn(fullRgn, fullRgn, holeRgn, RGN_DIFF);
        DeleteObject(holeRgn);
        SetWindowRgn(g_hudWnd, fullRgn, TRUE);
    }
}

void StopShortcutRecordingAndSync(bool publish) {
    if (!g_hotkeys.isRecording()) return;
    g_hotkeys.setRecording(false, false);
    g_tray.setTooltipSuffix(g_hotkeys.editTooltip());
    if (publish) PublishAll();
}

void ShowAndActivateManager() {
    if (!IsMgrAlive() || g_testMode) return;
    if (IsMgrMinimized()) {
        ShowWindow(g_mgrWnd, SW_RESTORE);
    } else {
        ShowWindow(g_mgrWnd, SW_SHOW);
    }
    SetForegroundWindow(g_mgrWnd);
    if (g_mgrCtrl) g_mgrCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void FocusHudForDirectEdit() {
    if (g_testMode || !g_hudWnd || !IsWindow(g_hudWnd)) return;
    HWND fg = GetForegroundWindow();
    if (fg && fg != g_hudWnd && fg != g_mgrWnd && fg != g_trayOwnerWnd && IsWindow(fg)) {
        g_prevForegroundBeforeHud = fg;
    }
    SetForegroundWindow(g_hudWnd);
    if (g_hudCtrl) g_hudCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

void ReleaseHudForegroundFocus() {
    if (g_testMode || !g_hudWnd || !IsWindow(g_hudWnd)) return;
    if (GetForegroundWindow() != g_hudWnd) {
        g_prevForegroundBeforeHud = nullptr;
        return;
    }
    if (IsMgrVisible() && !IsMgrMinimized() && !g_closingManager && !g_quitting) {
        SetForegroundWindow(g_mgrWnd);
        if (g_mgrCtrl) g_mgrCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        g_prevForegroundBeforeHud = nullptr;
        return;
    }
    if (g_prevForegroundBeforeHud && IsWindow(g_prevForegroundBeforeHud) &&
        IsWindowVisible(g_prevForegroundBeforeHud) && !IsIconic(g_prevForegroundBeforeHud) &&
        g_prevForegroundBeforeHud != g_hudWnd && g_prevForegroundBeforeHud != g_mgrWnd &&
        g_prevForegroundBeforeHud != g_trayOwnerWnd) {
        SetForegroundWindow(g_prevForegroundBeforeHud);
        g_prevForegroundBeforeHud = nullptr;
        return;
    }
    g_prevForegroundBeforeHud = nullptr;
    HWND target = nullptr;
    for (HWND w = GetWindow(g_hudWnd, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == g_hudWnd || w == g_mgrWnd || w == g_trayOwnerWnd) continue;
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        if (GetWindow(w, GW_OWNER) != nullptr) continue;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (ex & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) continue;
        RECT r{};
        if (!GetWindowRect(w, &r) || (r.right - r.left) <= 0 || (r.bottom - r.top) <= 0) continue;
        target = w;
        break;
    }
    if (target) {
        SetForegroundWindow(target);
    } else {
        HWND shell = GetShellWindow();
        if (shell && IsWindow(shell)) SetForegroundWindow(shell);
    }
}

void NotifyWheelResourcesImmediate(const std::string& faceId) {
    if (faceId.empty()) return;
    double now = NowMonotonicMs();
    g_pendingWheelIds.erase(faceId);
    g_recentWheelNotifyMs[faceId] = now;
    ++g_obsRevision;
    PublishObsState();
    if (HudMessagingReady()) {
        SendWebEvent(g_hudWv, "wheel-resources-change", Json::array({Json(faceId)}));
    } else if (g_wvState != WvState::Cold && g_wvState != WvState::Destroying) {
        g_pendingWake.dirtyWheelIds.insert(faceId);
    }
}

void QueueWheelResourcesChanged(const std::vector<std::string>& ids) {
    double now = NowMonotonicMs();
    bool added = false;
    for (const auto& id : ids) {
        if (id.empty()) continue;
        auto it = g_recentWheelNotifyMs.find(id);
        if (it != g_recentWheelNotifyMs.end() && (now - it->second) < 800.0) continue;
        g_pendingWheelIds.insert(id);
        added = true;
    }
    if (added && g_hudWnd && IsWindow(g_hudWnd)) {
        SetTimer(g_hudWnd, TIMER_WHEEL_DEBOUNCE, 150, nullptr);
    }
}

void FlushPendingWheelResources() {
    if (g_hudWnd && IsWindow(g_hudWnd)) KillTimer(g_hudWnd, TIMER_WHEEL_DEBOUNCE);
    if (g_pendingWheelIds.empty()) return;
    double now = NowMonotonicMs();
    Json arr = Json::array();
    for (const auto& id : g_pendingWheelIds) {
        arr.a.push_back(id);
        g_recentWheelNotifyMs[id] = now;
    }
    g_pendingWheelIds.clear();
    // Prune stale dedup entries to keep map bounded
    for (auto it = g_recentWheelNotifyMs.begin(); it != g_recentWheelNotifyMs.end(); ) {
        if (now - it->second > 5000.0) it = g_recentWheelNotifyMs.erase(it);
        else ++it;
    }
    ++g_obsRevision;
    PublishObsState();
    if (HudMessagingReady()) {
        SendWebEvent(g_hudWv, "wheel-resources-change", arr);
    } else if (g_wvState != WvState::Cold && g_wvState != WvState::Destroying) {
        for (const auto& item : arr.a) {
            if (item.isString() && !item.s.empty()) g_pendingWake.dirtyWheelIds.insert(item.s);
        }
    }
}

void SetHudInputCapture(bool capture, const std::string& reason = "现场编辑已暂停") {
    if (!g_hudWnd || !IsWindow(g_hudWnd)) return;
    bool changed = (g_sceneInputCaptured != capture);
    bool cancelled = (!capture && g_referenceInteracting);
    if (changed) {
        g_sceneInputCaptured = capture;
        LONG_PTR ex = GetWindowLongPtrW(g_hudWnd, GWL_EXSTYLE);
        if (capture) {
            ex &= ~(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
        } else {
            ex |= (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
        }
        SetWindowLongPtrW(g_hudWnd, GWL_EXSTYLE, ex);
        SetWindowPos(g_hudWnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    if (capture) {
        if (!g_testMode && GetForegroundWindow() == g_hudWnd && g_hudCtrl) {
            g_hudCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        }
    } else {
        g_referenceInteracting = false;
        ReleaseHudForegroundFocus();
    }
    if (cancelled && g_hudWv) {
        Json payload = Json::object();
        payload["reason"] = reason;
        SendWebEvent(g_hudWv, "scene-input-cancelled", payload);
    }
}

void RestoreDirectEditor(const DisplayInfo& d) {
    if (IsMgrMinimized()) {
        if (!g_reference.active) g_directEditor = DirectEditorState{};
        return;
    }
    if (!g_directSaved.valid) {
        g_directEditor = DirectEditorState{};
        if (IsMgrAlive() && (!g_mgrResizable || !g_mgrMaximizable)) {
            g_mgrResizable = true;
            g_mgrMaximizable = true;
        }
        return;
    }
    SavedMgrState saved = g_directSaved;
    g_directSaved = SavedMgrState{};
    g_directLayoutKey.clear();
    g_directEditor = DirectEditorState{};
    g_sceneDragging = false;
    if (!IsMgrAlive()) return;
    g_directChanging = true;
    g_mgrResizable = saved.resizable;
    g_mgrMaximizable = saved.maximizable;
    if (saved.hasPlacement) {
        WINDOWPLACEMENT wp = saved.placement;
        wp.length = sizeof(wp);
        if (g_closingManager || g_quitting) {
            wp.showCmd = SW_HIDE;
        } else if (saved.maximized) {
            if (g_referenceSuppressed && !IsMgrFocused()) {
                wp.showCmd = SW_SHOWNOACTIVATE;
                g_restoreMgrMaximized = true;
            } else {
                wp.showCmd = SW_SHOWMAXIMIZED;
            }
        } else if (saved.visible && !IsMgrMinimized()) {
            wp.showCmd = SW_SHOWNOACTIVATE;
        } else {
            wp.showCmd = SW_HIDE;
        }
        SetWindowPlacement(g_mgrWnd, &wp);
    } else {
        SetWindowPos(g_mgrWnd, nullptr, saved.normalRect.left, saved.normalRect.top,
                     saved.normalRect.right - saved.normalRect.left,
                     saved.normalRect.bottom - saved.normalRect.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (g_closingManager || g_quitting) {
            ShowWindow(g_mgrWnd, SW_HIDE);
        } else if (saved.maximized) {
            if (g_referenceSuppressed && !IsMgrFocused()) g_restoreMgrMaximized = true;
            else ShowWindow(g_mgrWnd, SW_MAXIMIZE);
        } else if (saved.visible && !IsMgrMinimized()) {
            ShowWindow(g_mgrWnd, SW_SHOWNOACTIVATE);
        }
    }
    CommitHudShape(d);
    g_directChanging = false;
}

void ReconcileDirectEditor(const DisplayInfo& d) {
    if (g_directChanging || g_testMode) return;
    if (!DirectRequested()) { RestoreDirectEditor(d); return; }
    bool entering = !g_directSaved.valid;
    bool mgrWasFocused = IsMgrFocused();
    if (!g_directSaved.valid) {
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        bool gotWp = (GetWindowPlacement(g_mgrWnd, &wp) != FALSE);
        g_directSaved.valid = true;
        g_directSaved.hasPlacement = gotWp;
        g_directSaved.placement = wp;
        g_directSaved.normalRect = wp.rcNormalPosition;
        g_directSaved.maximized = IsMgrMaximized() || g_restoreMgrMaximized;
        g_directSaved.resizable = g_mgrResizable;
        g_directSaved.maximizable = g_mgrMaximizable;
        g_directSaved.visible = IsMgrVisible();
        g_restoreMgrMaximized = false;
        g_directEditor = {true, false, true, false, {}};
        g_directChanging = true;
        if (IsMgrMaximized()) ShowWindow(g_mgrWnd, SW_RESTORE);
        g_mgrResizable = false;
        g_mgrMaximizable = false;
        g_directChanging = false;
    }
    if (g_sceneDragging) {
        if (IsMgrVisible()) {
            g_directChanging = true;
            ShowWindow(g_mgrWnd, SW_HIDE);
            g_directChanging = false;
        }
        return;
    }
    if (g_referenceGestureActive) return;

    std::string key = std::to_string(d.id) + ":" + std::to_string(d.dipW) + "x" + std::to_string(d.dipH) + ":" + std::to_string(g_directRegions.size());
    for (const auto& r : g_directRegions) {
        key += ";" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.right) + "," + std::to_string(r.bottom);
    }
    if (key == g_directLayoutKey) return;
    g_directLayoutKey = key;

    RECT prevMr{}, hostR{};
    GetWindowRect(g_mgrWnd, &prevMr);
    GetWindowRect(g_hudWnd, &hostR);
    RECT oldDip{
        static_cast<LONG>(std::lround((prevMr.left - hostR.left) / d.scaleFactor)),
        static_cast<LONG>(std::lround((prevMr.top - hostR.top) / d.scaleFactor)),
        static_cast<LONG>(std::lround((prevMr.right - hostR.left) / d.scaleFactor)),
        static_cast<LONG>(std::lround((prevMr.bottom - hostR.top) / d.scaleFactor))
    };

    RECT compact{};
    bool hasCompact = FindDirectSpace(d, 620, 500, &oldDip, compact) || FindDirectSpace(d, 600, 480, &oldDip, compact);
    if (hasCompact) compact = ExpandDirectHeight(d, compact);
    bool enterFull = !hasCompact && (entering || !g_directEditor.fullScreen);

    RECT tb{};
    bool hasTb = !hasCompact && FindDirectSpace(d, 220, 44, nullptr, tb);
    g_directEditor = {true, hasCompact, !hasCompact, hasTb, tb};

    g_directChanging = true;
    if (hasCompact) {
        int px = hostR.left + static_cast<int>(std::lround(compact.left * d.scaleFactor));
        int py = hostR.top + static_cast<int>(std::lround(compact.top * d.scaleFactor));
        int pw = static_cast<int>(std::lround((compact.right - compact.left) * d.scaleFactor));
        int ph = static_cast<int>(std::lround((compact.bottom - compact.top) * d.scaleFactor));
        SetWindowPos(g_mgrWnd, nullptr, px, py, pw, ph, SWP_NOZORDER | SWP_NOACTIVATE);
        if (!IsMgrVisible()) ShowWindow(g_mgrWnd, SW_SHOWNOACTIVATE);
    } else {
        if (IsMgrVisible()) ShowWindow(g_mgrWnd, SW_HIDE);
        if (enterFull && mgrWasFocused) {
            g_referenceInteracting = true;
            SetHudInputCapture(true);
            FocusHudForDirectEdit();
        }
    }
    CommitHudShape(d);
    g_directChanging = false;
}

// ============================================================================
// Built-in HUD Taskbar Z-Order Keeper (replaces SimRacingHudLayer.exe!)
// ============================================================================
bool IsTaskbarHwnd(HWND hwnd) {
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    return wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0;
}

void EnsureHudAboveTaskbar() {
    if (!g_hudLayerActive || g_testMode || !g_hudWnd || !IsWindowVisible(g_hudWnd) || IsIconic(g_hudWnd)) return;
    HMONITOR mon = MonitorFromWindow(g_hudWnd, MONITOR_DEFAULTTONULL);
    if (!mon) return;
    LONG_PTR ex = GetWindowLongPtrW(g_hudWnd, GWL_EXSTYLE);
    bool needRaise = ((ex & WS_EX_TOPMOST) == 0);
    if (!needRaise) {
        int guard = 0;
        for (HWND w = GetWindow(g_hudWnd, GW_HWNDPREV); w && ++guard < 256; w = GetWindow(w, GW_HWNDPREV)) {
            if (IsWindowVisible(w) && IsTaskbarHwnd(w) && MonitorFromWindow(w, MONITOR_DEFAULTTONULL) == mon) {
                needRaise = true;
                break;
            }
        }
    }
    if (needRaise) {
        SetWindowPos(g_hudWnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void CALLBACK HudLayerWinEventProc(HWINEVENTHOOK, DWORD evt, HWND hwnd, LONG idObject, LONG idChild, DWORD threadId, DWORD) {
    if (!g_hudLayerActive || g_testMode || idChild != 0 || !hwnd || threadId == GetCurrentThreadId()) return;
    if (evt == EVENT_OBJECT_REORDER) {
        if (hwnd != GetDesktopWindow() || idObject != OBJID_CLIENT) return;
    } else {
        if (idObject != OBJID_WINDOW) return;
        if (hwnd != g_hudWnd && !IsTaskbarHwnd(hwnd)) return;
    }
    EnsureHudAboveTaskbar();
}

void InitHudLayerHooks() {
    if (g_testMode) return;
    g_winHooks[0] = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER, nullptr, HudLayerWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    g_winHooks[1] = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, HudLayerWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
    g_winHooks[2] = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, HudLayerWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
}

void DisposeHudLayerHooks() {
    g_hudLayerActive = false;
    for (auto& h : g_winHooks) {
        if (h) { UnhookWinEvent(h); h = nullptr; }
    }
}

// ============================================================================
// Status Snapshot & Presentation
// ============================================================================
HudPresentation ComputeHudPresentation() {
    bool active = g_reference.active && !g_reference.paused && !g_referenceSuppressed;
    bool visible = active ? (g_reference.mode != "hidden") : g_desktopSettings.get("visible").asBool(false);
    bool preview = (g_vrManager.demandEpoch() >= 0) ||
                   (IsMgrAlive() && IsMgrVisible() && !IsMgrMinimized() && !g_closingManager);
    HudPresentation p;
    p.visible = visible;
    p.windowShown = visible || preview;
    p.opacity = visible ? 255 : 0;
    p.previewOnly = !visible && preview;
    return p;
}

Json DirectEditorJson() {
    Json d = Json::object();
    d["active"] = g_directEditor.active;
    d["compact"] = g_directEditor.compact;
    d["fullScreen"] = g_directEditor.fullScreen;
    if (g_directEditor.hasToolbar) {
        Json r = Json::object();
        r["x"] = static_cast<int>(g_directEditor.toolbarRect.left);
        r["y"] = static_cast<int>(g_directEditor.toolbarRect.top);
        r["width"] = static_cast<int>(g_directEditor.toolbarRect.right - g_directEditor.toolbarRect.left);
        r["height"] = static_cast<int>(g_directEditor.toolbarRect.bottom - g_directEditor.toolbarRect.top);
        d["toolbarRect"] = std::move(r);
    } else {
        d["toolbarRect"] = nullptr;
    }
    return d;
}

Json ReferenceJson(bool applySuppression) {
    Json r = Json::object();
    r["active"] = applySuppression ? (g_reference.active && !g_referenceSuppressed) : g_reference.active;
    r["paused"] = g_reference.paused;
    r["mode"] = g_reference.mode;
    return r;
}

Json BuildStatusJson() {
    auto ds = EnumerateDisplays();
    auto d = SelectedDisplay(ds);
    Json sc = g_hotkeys.stateJson();

    Json dispArr = Json::array();
    for (const auto& item : ds) {
        Json b = Json::object();
        b["x"] = item.dipX; b["y"] = item.dipY; b["width"] = item.dipW; b["height"] = item.dipH;
        Json row = Json::object();
        row["index"] = item.index;
        row["id"] = item.id;
        row["label"] = item.label;
        row["bounds"] = std::move(b);
        row["scaleFactor"] = item.scaleFactor;
        dispArr.a.push_back(std::move(row));
    }

    Json ctrl = Json::object();
    ctrl["pid"] = static_cast<int64_t>(GetCurrentProcessId());
    ctrl["session"] = g_controlSession;
    ctrl["ready"] = !g_hudNavigating;
    ctrl["managerOpen"] = IsMgrAlive();

    Json out = Json::object();
    out["vr"] = g_vrManager.stateJson();
    out["control"] = std::move(ctrl);
    out["visible"] = g_desktopSettings.get("visible").asBool(false);
    int page = std::max(1, std::min(2, g_desktopSettings.get("page").asInt(1)));
    out["page"] = page;
    out["reference"] = ReferenceJson(false);
    out["referenceSuppressed"] = g_referenceSuppressed;
    auto layState = g_hotkeys.singleStateJson(0);
    out["layoutShortcut"] = layState.get("accelerator");
    out["layoutShortcutState"] = g_hotkeys.legacyLayoutStateJson();
    out["shortcuts"] = sc.get("shortcuts");
    out["recording"] = g_hotkeys.isRecording();
    out["sceneInteractive"] = SceneInteractive();
    out["sceneInputCaptured"] = g_sceneInputCaptured;
    out["directEditor"] = DirectEditorJson();
    out["managerBounds"] = ManagerBoundsDip(d);
    out["monitor"] = g_desktopSettings.get("monitor").asInt(0);
    out["selectedDisplayId"] = d.id;
    out["displays"] = std::move(dispArr);
    out["maximized"] = IsMgrMaximized();
    out["resizable"] = g_mgrResizable;
    out["baseUrl"] = g_baseUrl;
    return out;
}

bool HudMessagingReady() {
    return !g_quitting && g_wvState == WvState::Active && !g_hudNavigating && !g_hudPaused && g_hudWv != nullptr;
}

bool HasHudRenderDemand() {
    return ComputeHudPresentation().windowShown || g_pendingWake.wantManager || g_mgrCreating;
}

bool HasWebViewDemand() {
    return HasHudRenderDemand() || IsMgrAlive() || g_closeBusy || g_closingManager ||
           g_minimizingManager || g_importDialogOpen.load(std::memory_order_acquire) ||
           (g_testMode && !g_testAllowAutoIdle);
}

bool NeedNativeTrayPoll() {
    return !g_quitting && !g_testMode && !HudMessagingReady();
}

void SyncNativeTrayPollTimer() {
    if (!g_hudWnd || !IsWindow(g_hudWnd)) return;
    bool need = NeedNativeTrayPoll();
    if (need && !g_idleTrayPollArmed) {
        g_idleTrayPollArmed = true;
        SetTimer(g_hudWnd, TIMER_IDLE_TRAY_POLL, 1200, nullptr);
        TrayPollTick();
    } else if (!need && g_idleTrayPollArmed) {
        g_idleTrayPollArmed = false;
        KillTimer(g_hudWnd, TIMER_IDLE_TRAY_POLL);
    }
}

void TrayPollTick() {
    if (!NeedNativeTrayPoll()) return;
    if (g_trayPollInFlight.exchange(true, std::memory_order_acq_rel)) return;
    int port = g_bridgePort;
    if (!SpawnDetachedThread([port] {
            std::string body;
            bool ok = HttpGetLocal(port, L"/state", body, 800);
            Json report = Json::object();
            bool valid = false;
            if (ok) {
                Json s;
                if (JsonParser::parse(body, s) && s.isObject() && s.get("hardware").isObject()) {
                    report["hardware"] = s.get("hardware");
                    report["sourceTimestamp"] = s.get("timestamp");
                    report["error"] = s.get("error").isString() ? s.get("error") : Json("");
                    report["devices"] = s.get("devices").isArray() ? s.get("devices") : Json::array();
                    valid = true;
                }
            }
            g_trayPollInFlight.store(false, std::memory_order_release);
            if (valid) {
                PostUiTask([report = std::move(report)] {
                    if (NeedNativeTrayPoll()) g_tray.acceptState(report);
                });
            }
        })) {
        g_trayPollInFlight.store(false, std::memory_order_release);
    }
}

void ClearMgrCreating(bool triggerApply) {
    bool was = g_mgrCreating;
    g_mgrCreating = false;
    if (g_hudWnd && IsWindow(g_hudWnd)) KillTimer(g_hudWnd, TIMER_MGR_CREATE_TIMEOUT);
    if (was && triggerApply && !g_quitting) {
        PostUiTask([] { ApplyAll(); });
    }
}

void ResetWvCreateBackoff() {
    g_wvCreateFailures = 0;
    g_nextWvCreateRetryMs = 0.0;
    if (g_hudWnd && IsWindow(g_hudWnd)) KillTimer(g_hudWnd, TIMER_WV_CREATE_RETRY);
}

void PublishVrDemand() {
    if (!HudMessagingReady()) return;
    int epoch = (g_directEditor.active || g_reference.active) ? -1 : g_vrManager.demandEpoch();
    if (epoch == g_lastVrDemand) return;
    if (epoch < 0) g_vrManager.pause();
    g_lastVrDemand = epoch;
    SendWebEvent(g_hudWv, "vr-capture", epoch >= 0 ? Json(epoch) : Json(nullptr));
}

void PublishAll() {
    PublishVrDemand();
    if (g_mgrWv && IsMgrAlive()) {
        Json st = BuildStatusJson();
        std::string txt = st.dump();
        if (txt != g_lastManagerState) {
            g_lastManagerState = txt;
            SendWebEvent(g_mgrWv, "manager-state", st);
        }
    }
    if (HudMessagingReady()) {
        auto ds = EnumerateDisplays();
        auto d = SelectedDisplay(ds);
        Json interaction = Json::object();
        interaction["sceneInteractive"] = SceneInteractive();
        interaction["sceneInputCaptured"] = g_sceneInputCaptured;
        interaction["directEditor"] = DirectEditorJson();
        interaction["managerBounds"] = ManagerBoundsDip(d);
        std::string ht = interaction.dump();
        if (ht != g_lastHostState) {
            g_lastHostState = ht;
            SendWebEvent(g_hudWv, "manager-state", interaction);
        }
        Json ref = ReferenceJson(true);
        for (const auto& kv : interaction.o) ref[kv.first] = kv.second;
        std::string rt = ref.dump();
        if (rt != g_lastReferenceState) {
            g_lastReferenceState = rt;
            SendWebEvent(g_hudWv, "ui-reference", ref);
        }
    }
}

void LoadHudIfNeeded(const DisplayInfo& d) {
    if (g_quitting || IsMgrAlive()) return;
    if (g_wvState == WvState::Suspending || g_wvState == WvState::Suspended) {
        if (g_loadedRevision != g_hudRevision) g_pendingWake.needReload = true;
        return;
    }
    if ((g_wvState != WvState::Active && g_wvState != WvState::Creating) || !g_hudWv) return;
    if (g_loadedRevision == g_hudRevision) return;
    g_loadedRevision = g_hudRevision;
    g_reloadAttempts = 0;
    KillTimer(g_hudWnd, TIMER_HUD_RECOVERY);
    int page = std::max(1, std::min(2, g_desktopSettings.get("page").asInt(1)));
    Json scene = ComputeDesktopScene(g_desktopSettings, d);
    // URL-encode scene JSON
    std::string raw = scene.dump();
    std::string enc;
    enc.reserve(raw.size() * 2);
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (unsigned char c : raw) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            enc.push_back(static_cast<char>(c));
        } else {
            enc.push_back('%');
            enc.push_back(kHex[(c >> 4) & 0xF]);
            enc.push_back(kHex[c & 0xF]);
        }
    }
    std::string url = g_baseUrl + "?page=" + std::to_string(page) + "&edit=0&desktop=1&stage=" + enc + "&v=" + std::to_string(g_hudRevision);
    NavigateHud(url);
}

void ApplyAll() {
    if (g_quitting || !g_hudWnd || !IsWindow(g_hudWnd)) return;
    if (g_applying) { g_applyAgain = true; return; }
    g_applying = true;

    // Stage 1: Display geometry, layout scene persistence, direct-editor shape (no HUD messages yet)
    auto ds = EnumerateDisplays();
    auto d = SelectedDisplay(ds);
    Json scene = ComputeDesktopScene(g_desktopSettings, d);

    std::string bKey = std::to_string(d.id) + ":" + std::to_string(d.physBounds.left) + "," +
                       std::to_string(d.physBounds.top) + "," + std::to_string(d.physBounds.right) + "," +
                       std::to_string(d.physBounds.bottom);
    if (bKey != g_lastBoundsKey) {
        g_lastBoundsKey = bKey;
        if (!g_testMode) {
            SetWindowPos(g_hudWnd, nullptr, d.physBounds.left, d.physBounds.top,
                         d.physBounds.right - d.physBounds.left,
                         d.physBounds.bottom - d.physBounds.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    std::string sKey = scene.dump();
    bool sceneDirty = (sKey != g_lastSceneKey);
    if (sceneDirty) {
        SaveSceneToLayout(scene);
    }

    ReconcileDirectEditor(d);
    SetHudInputCapture(SceneInteractive());
    CommitHudShape(d);

    // Stage 2: WebView2 lifecycle transitions -> LoadHudIfNeeded -> Active pause/wake & intent flush
    bool wantWv = HasWebViewDemand();
    bool wantHud = HasHudRenderDemand();

    // 2a. Lifecycle transitions
    if (wantWv) {
        if (g_idleSuspendArmed) {
            KillTimer(g_hudWnd, TIMER_IDLE_SUSPEND);
            g_idleSuspendArmed = false;
        }
        KillTimer(g_hudWnd, TIMER_IDLE_ACK);
        KillTimer(g_hudWnd, TIMER_IDLE_DESTROY);

        if (g_wvState == WvState::Cold) {
            StartWebViewCreation(false);
        } else if (g_wvState == WvState::Destroying) {
            g_wakeAfterDestroy = true;
        } else if (g_wvState == WvState::Suspending && g_trySuspendInFlight) {
            // Invalidate in-flight TrySuspend; preserve g_pendingWake until TrySuspendHandler settles
            ++g_suspendSeq;
        } else if (g_wvState == WvState::Suspending || g_wvState == WvState::Suspended) {
            HotWakeWebView();
        }
    } else if (g_wvState == WvState::Destroying) {
        g_wakeAfterDestroy = false;
    }

    // 2b. Navigate HUD if needed (before flushing wantManager so reload never races with window.open)
    LoadHudIfNeeded(d);

    // 2c. Active && !g_hudNavigating pause/resume and intent flush
    if (g_wvState == WvState::Active && !g_hudNavigating && g_hudWv) {
        if (wantHud) {
            if (g_hudPaused) {
                g_hudPaused = false;
                g_hudPowerMode = "active";
                g_lastSceneKey.clear();
                g_lastPage = -1;
                g_lastHostState.clear();
                g_lastReferenceState.clear();
                g_lastVrDemand = -2;
                Json p = Json::object();
                p["mode"] = "active";
                SendWebEvent(g_hudWv, "power-state", p);
            }
            // Unconditionally flush pending intents whenever HUD is active & unpaused
            if (g_pendingWake.dirtyLayout) {
                g_pendingWake.dirtyLayout = false;
                SendWebEvent(g_hudWv, "layout-change", Json(true));
            }
            if (!g_pendingWake.dirtyWheelIds.empty()) {
                Json arr = Json::array();
                for (const auto& id : g_pendingWake.dirtyWheelIds) arr.a.push_back(id);
                g_pendingWake.dirtyWheelIds.clear();
                SendWebEvent(g_hudWv, "wheel-resources-change", arr);
            }
            if (g_pendingWake.pendingResetGPeak) {
                g_pendingWake.pendingResetGPeak = false;
                ExecJs(g_hudWv, "window.OverlayUIHost?.resetGPeak?.()");
            }
            if (g_pendingWake.wantManager && !IsMgrAlive() && !g_closeBusy && !g_closingManager) {
                std::string mgrPage = g_pendingWake.managerPage;
                bool mgrActivate = g_pendingWake.activate;
                g_pendingWake.wantManager = false;
                g_mgrCreating = true;
                SetTimer(g_hudWnd, TIMER_MGR_CREATE_TIMEOUT, 8000, nullptr);
                Json pJson(mgrPage);
                std::string js = "!!window.OverlayUIHost && (window.OverlayUIHost.open(" + pJson.dump() + "," +
                                 (mgrActivate && !g_testMode ? "true" : "false") + "),true)";
                uint64_t ep = g_wvEpoch;
                ExecJs(g_hudWv, js, [ep](bool ok, std::string res) {
                    if (ep == g_wvEpoch && (!ok || res != "true")) {
                        ClearMgrCreating(true);
                    }
                });
            }
        } else {
            if (!g_hudPaused) {
                g_hudPaused = true;
                g_hudPowerMode = "pause";
                g_lastVrDemand = -2;
                g_vrManager.pause();
                Json p = Json::object();
                p["mode"] = "pause";
                SendWebEvent(g_hudWv, "power-state", p);
            }
            if (!wantWv && !g_idleSuspendArmed) {
                g_idleSuspendArmed = true;
                SetTimer(g_hudWnd, TIMER_IDLE_SUSPEND, g_idleSuspendMs, nullptr);
            }
        }
    }

    // Stage 3: Visual & WebView2 controller visibility commit
    HudPresentation pres = ComputeHudPresentation();
    bool hudRenderReady = HudMessagingReady();

    if (g_hudCtrl && g_wvState != WvState::Cold && g_wvState != WvState::Destroying) {
        bool wantCtrlVisible = (g_wvState == WvState::Active && !g_trySuspendInFlight) &&
                               (pres.windowShown || (g_testMode && !g_testAllowAutoIdle));
        if (wantCtrlVisible != g_hudCtrlVisible) {
            g_hudCtrl->put_IsVisible(wantCtrlVisible ? TRUE : FALSE);
            g_hudCtrlVisible = wantCtrlVisible;
        }
    }

    if (!g_testMode) {
        bool wantVisibleOnScreen = (hudRenderReady && pres.visible);
        bool wantWindowShown = (g_wvState == WvState::Active && !g_trySuspendInFlight && pres.windowShown);
        bool firstApply = !g_hudPresentationApplied;
        bool visChanged = firstApply || (wantVisibleOnScreen != g_hudVisibleStyle);
        bool shownChanged = firstApply || (wantWindowShown != g_hudWindowShown);
        bool revealing = wantVisibleOnScreen && !g_hudVisibleStyle;
        if (!wantVisibleOnScreen && g_hudVisibleStyle) {
            SetLayeredWindowAttributes(g_hudWnd, 0, 0, LWA_ALPHA);
            g_hudOpacity = 0;
        }
        g_hudLayerActive = wantVisibleOnScreen;
        if (visChanged || shownChanged) {
            SetWindowPos(g_hudWnd, wantVisibleOnScreen ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (shownChanged) {
            g_hudWindowShown = wantWindowShown;
            ShowWindow(g_hudWnd, wantWindowShown ? SW_SHOWNOACTIVATE : SW_HIDE);
            CommitHudShape(d);
        }
        if (revealing) {
            EnsureHudAboveTaskbar();
            SetLayeredWindowAttributes(g_hudWnd, 0, 255, LWA_ALPHA);
            g_hudOpacity = 255;
        }
        g_hudVisibleStyle = wantVisibleOnScreen;
        g_hudPresentationApplied = true;
    }

    // Stage 4: Messaging, VR gate, PublishAll, native idle tray poll
    if (HudMessagingReady()) {
        if (sKey != g_lastSceneKey) {
            g_lastSceneKey = sKey;
            SendWebEvent(g_hudWv, "scene-change", scene);
        }
        int page = std::max(1, std::min(2, g_desktopSettings.get("page").asInt(1)));
        if (page != g_lastPage) {
            g_lastPage = page;
            SendWebEvent(g_hudWv, "ui-page", Json(page));
        }
    }

    UpdateVrGate();
    PublishAll();
    SyncNativeTrayPollTimer();

    g_applying = false;
    if (g_applyAgain) {
        g_applyAgain = false;
        PostUiTask([] { ApplyAll(); });
    }
}

// ============================================================================
// WebView2 Messaging & JS Execution Helpers
// ============================================================================
void SendWebEvent(ICoreWebView2* wv, const std::string& eventName, const Json& payload) {
    if (!wv) return;
    Json msg = Json::object();
    msg["event"] = eventName;
    msg["payload"] = payload;
    std::wstring w = Utf8ToWide(msg.dump());
    wv->PostWebMessageAsJson(w.c_str());
}

void ReplyWebMessage(ICoreWebView2* wv, int64_t id, const Json& data, bool rejected, const std::string& err) {
    if (!wv || id <= 0) return;
    Json msg = Json::object();
    msg["replyId"] = id;
    if (rejected) {
        msg["rejected"] = true;
        msg["error"] = err;
    } else {
        msg["data"] = data;
    }
    std::wstring w = Utf8ToWide(msg.dump());
    wv->PostWebMessageAsJson(w.c_str());
}

class ExecJsHandler : public ICoreWebView2ExecuteScriptCompletedHandler {
    std::atomic<ULONG> ref_{1};
    std::function<void(bool, std::string)> cb_;
public:
    explicit ExecJsHandler(std::function<void(bool, std::string)> cb) : cb_(std::move(cb)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2ExecuteScriptCompletedHandler) {
            *ppv = static_cast<ICoreWebView2ExecuteScriptCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, LPCWSTR resultJson) override {
        if (cb_) cb_(SUCCEEDED(hr), resultJson ? WideToUtf8(resultJson) : "");
        return S_OK;
    }
};

void ExecJs(ICoreWebView2* wv, const std::string& script, std::function<void(bool, std::string)> cb) {
    if (!wv) { if (cb) cb(false, ""); return; }
    std::wstring w = Utf8ToWide(script);
    if (cb) {
        auto* h = new ExecJsHandler(std::move(cb));
        wv->ExecuteScript(w.c_str(), h);
        h->Release();
    } else {
        wv->ExecuteScript(w.c_str(), nullptr);
    }
}

void CallJsAsync(bool isManager, ICoreWebView2* wv, const std::string& asyncFnExpr,
                 std::function<void(bool, Json)> cb, DWORD timeoutMs) {
    if (!wv) {
        if (cb) cb(false, Json(nullptr));
        return;
    }
    int64_t callId = g_nextAsyncCallId++;
    g_asyncCalls[callId] = PendingAsyncCall{isManager, NowMonotonicMs() + static_cast<double>(timeoutMs), std::move(cb)};
    std::string script = "window.__sroCallAsync ? window.__sroCallAsync(" + std::to_string(callId) + "," + asyncFnExpr + ") : false";
    ExecJs(wv, script, [callId](bool ok, std::string res) {
        if (!ok || res == "false") {
            ResolveAsyncCall(callId, false, Json("async bridge unavailable"));
        }
    });
}

void ResolveAsyncCall(int64_t callId, bool ok, const Json& val) {
    auto it = g_asyncCalls.find(callId);
    if (it == g_asyncCalls.end()) return;
    auto cb = std::move(it->second.cb);
    g_asyncCalls.erase(it);
    if (cb) cb(ok, val);
}

void CancelAsyncCalls(bool managerOnly) {
    std::vector<std::function<void(bool, Json)>> cbs;
    for (auto it = g_asyncCalls.begin(); it != g_asyncCalls.end(); ) {
        if (!managerOnly || it->second.isManager) {
            cbs.push_back(std::move(it->second.cb));
            it = g_asyncCalls.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& cb : cbs) if (cb) cb(false, Json("cancelled"));
}

void GcExpiredAsyncCalls() {
    double now = NowMonotonicMs();
    std::vector<std::function<void(bool, Json)>> cbs;
    for (auto it = g_asyncCalls.begin(); it != g_asyncCalls.end(); ) {
        if (now >= it->second.deadlineMs) {
            cbs.push_back(std::move(it->second.cb));
            it = g_asyncCalls.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& cb : cbs) if (cb) cb(false, Json("timeout"));
}

void NavigateHud(const std::string& url) {
    if (!g_hudWv) return;
    g_hudNavigating = true;
    g_hudPaused = false;
    g_hudPowerMode = "active";
    ++g_navEpoch;
    if (g_navDoneEv) ResetEvent(g_navDoneEv);
    UpdateVrGate();
    g_lastVrDemand = -2;
    g_vrManager.pause();
    SetHudInputCapture(false);
    g_tray.invalidate();
    SyncNativeTrayPollTimer();
    std::wstring w = Utf8ToWide(url);
    g_hudWv->Navigate(w.c_str());
}

// Blocking helper (called ONLY from worker threads!) to run synchronous JS on WebView2 and wait for result
bool ExecJsOnUiAndWait(ICoreWebView2** wvSlot, const std::string& script, std::string& outJson, DWORD timeoutMs = 8000) {
    struct SyncCtx {
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool ok = false;
        std::string result;
        ~SyncCtx() { if (ev) CloseHandle(ev); }
    };
    auto ctx = std::make_shared<SyncCtx>();
    PostUiTask([wvSlot, script, ctx] {
        ICoreWebView2* wv = wvSlot ? *wvSlot : nullptr;
        if (!wv) { SetEvent(ctx->ev); return; }
        ExecJs(wv, script, [ctx](bool ok, std::string res) {
            ctx->ok = ok;
            ctx->result = std::move(res);
            SetEvent(ctx->ev);
        });
    });
    HANDLE waits[2] = {g_quittingEv, ctx->ev};
    if (WaitForMultipleObjects(2, waits, FALSE, timeoutMs) != WAIT_OBJECT_0 + 1) return false;
    outJson = std::move(ctx->result);
    return ctx->ok;
}

// Blocking helper (called ONLY from worker threads!) to await an async Promise JS call via __sroCallAsync
bool CallJsAsyncOnUiAndWait(bool isManager, ICoreWebView2** wvSlot, const std::string& asyncFnExpr, Json& outVal, DWORD timeoutMs = 8000) {
    struct AsyncCtx {
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool ok = false;
        Json val;
        ~AsyncCtx() { if (ev) CloseHandle(ev); }
    };
    auto ctx = std::make_shared<AsyncCtx>();
    PostUiTask([isManager, wvSlot, asyncFnExpr, timeoutMs, ctx] {
        ICoreWebView2* wv = wvSlot ? *wvSlot : nullptr;
        if (!wv) { SetEvent(ctx->ev); return; }
        CallJsAsync(isManager, wv, asyncFnExpr, [ctx](bool ok, Json val) {
            ctx->ok = ok;
            ctx->val = std::move(val);
            SetEvent(ctx->ev);
        }, timeoutMs);
    });
    HANDLE waits[2] = {g_quittingEv, ctx->ev};
    if (WaitForMultipleObjects(2, waits, FALSE, timeoutMs + 500) != WAIT_OBJECT_0 + 1) return false;
    outVal = std::move(ctx->val);
    return ctx->ok;
}

// Blocking helper (worker thread) to reload HUD after component/module update and verify ready
bool ReloadHudAndVerifyFromWorker(const std::string& expectedRev, std::string& err) {
    struct WaitCtx {
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool ok = false;
        uint64_t targetEpoch = 0;
        std::string err;
        ~WaitCtx() { if (ev) CloseHandle(ev); }
    };
    auto ctx = std::make_shared<WaitCtx>();
    PostUiTask([ctx] {
        if (g_quitting || !g_hudWv) { ctx->err = "叠加层已退出"; SetEvent(ctx->ev); return; }
        ++g_hudRevision;
        ++g_obsRevision;
        g_loadedRevision = g_hudRevision;
        auto ds = EnumerateDisplays();
        auto d = SelectedDisplay(ds);
        int page = std::max(1, std::min(2, g_desktopSettings.get("page").asInt(1)));
        Json scene = ComputeDesktopScene(g_desktopSettings, d);
        std::string raw = scene.dump();
        std::string enc;
        static constexpr char kHex[] = "0123456789ABCDEF";
        for (unsigned char c : raw) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') enc.push_back(static_cast<char>(c));
            else { enc.push_back('%'); enc.push_back(kHex[(c >> 4) & 0xF]); enc.push_back(kHex[c & 0xF]); }
        }
        NavigateHud(g_baseUrl + "?page=" + std::to_string(page) + "&edit=0&desktop=1&stage=" + enc + "&v=" + std::to_string(g_hudRevision));
        ctx->targetEpoch = g_navEpoch.load(std::memory_order_acquire);
        ctx->ok = true;
        SetEvent(ctx->ev);
    });
    HANDLE initWaits[2] = {g_quittingEv, ctx->ev};
    DWORD iw = WaitForMultipleObjects(2, initWaits, FALSE, 5000);
    if (iw != WAIT_OBJECT_0 + 1) {
        err = (iw == WAIT_OBJECT_0) ? "叠加层已退出" : "刷新超时";
        return false;
    }
    if (!ctx->ok) {
        err = ctx->err.empty() ? "刷新失败" : ctx->err;
        return false;
    }

    // Wait for the NEW navigation (matching targetEpoch) to complete so we never read stale componentRuntimeReady
    double navDeadline = NowMonotonicMs() + 8000.0;
    while (g_navCompletedEpoch.load(std::memory_order_acquire) < ctx->targetEpoch) {
        double rem = navDeadline - NowMonotonicMs();
        if (rem <= 0) { err = "组件页面载入超时"; return false; }
        HANDLE navWaits[2] = {g_quittingEv, g_navDoneEv};
        DWORD nw = WaitForMultipleObjects(2, navWaits, FALSE, static_cast<DWORD>(std::min(rem, 500.0)));
        if (nw == WAIT_OBJECT_0) { err = "叠加层已退出"; return false; }
        if (nw == WAIT_OBJECT_0 + 1 && g_navCompletedEpoch.load(std::memory_order_acquire) < ctx->targetEpoch) {
            Sleep(50);
        }
    }

    // Wait up to 8s for componentRuntimeReady (which is a Promise in overlay.js!) on the newly loaded HUD
    double deadline = NowMonotonicMs() + 8000.0;
    while (NowMonotonicMs() < deadline && !g_quitting) {
        Json j;
        if (CallJsAsyncOnUiAndWait(false, &g_hudWv, "async () => (await window.componentRuntimeReady) || null", j, 3000) && j.isObject()) {
            if (j.get("ok").asBool(false)) {
                if (!expectedRev.empty() && j.get("revision").asStr() != expectedRev) {
                    err = "组件选择版本与运行端不一致";
                    return false;
                }
                Json ign;
                CallJsAsyncOnUiAndWait(true, &g_mgrWv, "async () => { await window.OverlayManager?.reconnectHost?.(); return true; }", ign, 3000);
                PostUiTask([] { PublishObsState(); });
                return true;
            } else {
                err = j.get("error").asStr("组件注册未完成");
                return false;
            }
        }
        Sleep(100);
    }
    err = "组件页面载入超时";
    return false;
}

// ============================================================================
// Manager Window Actions & Lifecycle
// ============================================================================
void ShowManagerAfterCloseDeclined(std::function<void()> onDone = nullptr) {
    if (!IsMgrAlive()) {
        if (onDone) onDone();
        return;
    }
    auto reveal = [onDone]() {
        if (IsMgrAlive()) {
            if (g_testMode) {
                if (IsMgrMinimized()) ShowWindow(g_mgrWnd, SW_RESTORE);
                ShowWindow(g_mgrWnd, SW_SHOWNOACTIVATE);
            } else {
                ShowAndActivateManager();
            }
        }
        if (onDone) onDone();
    };
    if ((g_directSaved.valid || g_directEditor.active) && g_mgrWv) {
        CallJsAsync(true, g_mgrWv,
            "async () => { await window.OverlayManager?.setReferenceMode?.('ghost'); return true; }",
            [reveal](bool, Json) {
                reveal();
            }, 3000);
    } else {
        reveal();
    }
}

void CloseManager(bool quit) {
    if (!IsMgrAlive() || g_closingManager || g_closeBusy) {
        if (quit) {
            g_quitAfterManager = true;
            if (!IsMgrAlive()) PostMessageW(g_hudWnd, WM_EXIT_APP, 0, 0);
        }
        return;
    }
    StopShortcutRecordingAndSync(false);
    g_closeBusy = true;
    SetHudInputCapture(false);
    PublishAll();

    auto finalizeClose = [quit]() {
        g_quitAfterManager = g_quitAfterManager || quit;
        g_closingManager = true;
        g_reference = {false, false, "ghost"};
        if (!g_quitAfterManager) ApplyAll();
        if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
        g_closingManager = false;
        if (g_quitAfterManager) {
            PostMessageW(g_hudWnd, WM_EXIT_APP, 0, 0);
        } else {
            ApplyAll();
        }
    };

    if (!g_mgrWv) {
        g_closeBusy = false;
        finalizeClose();
        return;
    }

    CallJsAsync(true, g_mgrWv,
        "async () => { if (typeof window.OverlayManager?.requestClose !== 'function') return { ready: false, allow: true }; return { ready: true, allow: !!(await window.OverlayManager.requestClose()) }; }",
        [finalizeClose](bool ok, Json val) {
            g_closeBusy = false;
            bool explicitlyDeclined = ok && val.isObject() &&
                                      val.get("ready").asBool(false) &&
                                      !val.get("allow").asBool(false);
            if (explicitlyDeclined) {
                g_quitAfterManager = false;
                ShowManagerAfterCloseDeclined([] { ApplyAll(); });
                return;
            }
            finalizeClose();
        }, 8000);
}

void MinimizeManager(std::function<void(bool)> onDone) {
    if (!IsMgrAlive() || g_closingManager || g_closeBusy) {
        if (onDone) onDone(false);
        return;
    }
    g_minimizingManager = true;
    g_closeBusy = true;
    bool alreadyMin = IsMgrMinimized();

    auto finishMinimize = [alreadyMin, onDone](bool ok, Json val) {
        g_closeBusy = false;
        StopShortcutRecordingAndSync(false);
        if (!IsMgrAlive()) {
            g_minimizingManager = false;
            if (onDone) onDone(false);
            if (g_quitAfterManager) PostMessageW(g_hudWnd, WM_EXIT_APP, 0, 0);
            return;
        }
        bool explicitlyDeclined = ok && val.isObject() &&
                                  val.get("ready").asBool(false) &&
                                  !val.get("allow").asBool(false);
        if (explicitlyDeclined) {
            g_minimizingManager = false;
            ShowManagerAfterCloseDeclined([] { ApplyAll(); });
            if (onDone) onDone(false);
            if (g_quitAfterManager) CloseManager(true);
            return;
        }
        g_reference = {false, false, "ghost"};
        g_referenceSuppressed = false;
        g_sceneDragging = false;
        g_referenceGestureActive = false;
        g_mgrWasMinimized = true;
        if (!alreadyMin && IsMgrAlive()) {
            ShowWindow(g_mgrWnd, SW_MINIMIZE);
        }
        g_minimizingManager = false;
        ApplyAll();
        if (g_mgrWv) SendWebEvent(g_mgrWv, "manager-suspended", Json(IsMgrMinimized()));
        if (onDone) onDone(true);
        if (g_quitAfterManager) CloseManager(true);
    };

    if (!g_mgrWv) {
        Json allow = Json::object();
        allow["ready"] = false;
        allow["allow"] = true;
        finishMinimize(true, allow);
        return;
    }

    CallJsAsync(true, g_mgrWv,
        "async () => { if (typeof window.OverlayManager?.prepareMinimize !== 'function') return { ready: false, allow: true }; return { ready: true, allow: !!(await window.OverlayManager.prepareMinimize()) }; }",
        finishMinimize, 8000);
}

void OpenManager(const std::string& page, bool activate) {
    if (g_quitting || g_closeBusy || g_closingManager) return;
    if (g_wvState == WvState::Cold) ResetWvCreateBackoff();
    if (!IsMgrAlive()) {
        g_pendingWake.wantManager = true;
        g_pendingWake.managerPage = page;
        g_pendingWake.activate = activate;
        ApplyAll();
        return;
    }
    if (activate && !g_testMode && IsMgrMinimized()) ShowWindow(g_mgrWnd, SW_RESTORE);
    Json pJson(page);
    CallJsAsync(true, g_mgrWv,
        "async () => (typeof window.OverlayManager?.navigate === 'function' ? { ready: true, opened: (await window.OverlayManager.navigate(" + pJson.dump() + ")) === true } : { ready: false, opened: false })",
        [page, activate](bool ok, Json val) {
            if (!IsMgrAlive()) return;
            if (!ok || !val.isObject() || !val.get("ready").asBool(false) || !val.get("opened").asBool(false)) {
                return;
            }
            if (page != "layout" || !g_directEditor.active) {
                if (activate && !g_testMode) {
                    ShowAndActivateManager();
                } else if (!IsMgrVisible()) {
                    ShowWindow(g_mgrWnd, SW_SHOWNOACTIVATE);
                }
            }
        }, 6000);
}

void ToggleOverlayVisibility() {
    if (g_quitting || g_closeBusy || g_closingManager) return;
    auto pres = ComputeHudPresentation();
    bool nextVisible = !pres.visible;
    Json next = g_desktopSettings;
    next["visible"] = nextVisible;
    if (!StoreDesktopSettings(next)) return;
    g_referenceSuppressed = g_reference.active && !g_reference.paused;
    if (nextVisible && g_wvState == WvState::Cold) ResetWvCreateBackoff();
    ApplyAll();
}

void ResetGPeak() {
    if (HudMessagingReady()) {
        ExecJs(g_hudWv, "window.OverlayUIHost?.resetGPeak?.()");
    } else if (g_wvState == WvState::Suspending || g_wvState == WvState::Suspended ||
               (g_wvState == WvState::Active && g_hudPaused) || g_wvState == WvState::Creating) {
        g_pendingWake.pendingResetGPeak = true;
    }
    // In Cold / Destroying states sessionStorage is already gone; do not wake WebView2.
}

void LayoutShortcutAction() {
    if (IsMgrAlive() && g_reference.active && !IsMgrMinimized()) {
        ExecJs(g_mgrWv, "window.OverlayManager?.finishEditing?.()");
    } else {
        OpenManager("layout", true);
    }
}

// ============================================================================
// IPC Message Dispatcher (handles ALL 53 window.desktopOverlay methods!)
// ============================================================================
using ReplyFn = std::function<void(const Json&)>;

void HandleWebMessage(bool isManager, const Json& msg, ReplyFn replyFn) {
    if (!msg.isObject()) return;
    std::string op = msg.get("op").asStr();
    const auto& args = msg.get("args");
    auto arg = [&](size_t idx) -> const Json& {
        static const Json kNull;
        return (args.isArray() && idx < args.a.size()) ? args.a[idx] : kNull;
    };

    auto reply = [&](const Json& data) { if (replyFn) replyFn(data); };
    auto deny = [&](const std::string& err) {
        Json r = Json::object(); r["ok"] = false; r["error"] = err;
        reply(r);
    };

    // --- Internal async Promise bridge reply ---
    if (op == "__async-reply") {
        int64_t callId = arg(0).asInt64(0);
        bool ok = arg(1).asBool(false);
        ResolveAsyncCall(callId, ok, arg(2));
        return;
    }

    // --- One-way / window drag & 8-way resize (post to MgrWndProc to avoid re-entering DrainUiTasks modal loop) ---
    if (op == "window-drag-start") {
        if (isManager && IsMgrAlive() && !g_testMode && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
            PostMessageW(g_mgrWnd, WM_APP_START_DRAG, 0, 0);
        }
        return;
    }
    if (op == "window-resize-start") {
        if (isManager && IsMgrAlive() && !g_testMode && g_mgrResizable && !IsMgrMaximized() &&
            (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
            int dir = arg(0).asInt(0);
            if (dir >= 1 && dir <= 8) {
                PostMessageW(g_mgrWnd, WM_APP_START_RESIZE, static_cast<WPARAM>(dir), 0);
            }
        }
        return;
    }
    if (op == "tray-input-state") {
        if (!isManager && HudMessagingReady()) g_tray.acceptState(arg(0));
        return;
    }
    if (op == "power-idle-ack") {
        if (!isManager) {
            uint64_t seq = static_cast<uint64_t>(arg(0).asInt64(0));
            if (g_wvState == WvState::Suspending && !g_trySuspendInFlight && seq == g_suspendSeq && !HasWebViewDemand()) {
                KillTimer(g_hudWnd, TIMER_IDLE_ACK);
                PerformNativeSuspend(seq);
            }
        }
        return;
    }
    if (op == "edit-finish") {
        if (isManager) CloseManager(false);
        return;
    }
    if (op == "manager-open") {
        if (!isManager) OpenManager(arg(0).asStr("overview"), true);
        return;
    }

    // --- Manager State & Window Actions ---
    if (op == "manager-state") {
        if (!isManager) { deny("非当前管理页面"); return; }
        Json st = BuildStatusJson();
        st["ok"] = true;
        reply(st);
        return;
    }
    if (op == "window-action") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string action = arg(0).asStr();
        if (action == "minimize") {
            MinimizeManager([replyFn](bool ok) {
                if (replyFn) {
                    Json st = BuildStatusJson();
                    st["ok"] = ok;
                    replyFn(st);
                }
            });
        } else if (action == "maximize") {
            if (IsMgrAlive() && g_mgrMaximizable) {
                ShowWindow(g_mgrWnd, IsMgrMaximized() ? SW_RESTORE : SW_MAXIMIZE);
            }
            PublishAll();
            Json st = BuildStatusJson(); st["ok"] = true; reply(st);
        } else if (action == "close") {
            CloseManager(false);
            Json r = Json::object(); r["ok"] = true; reply(r);
        } else {
            deny("未知窗口操作");
        }
        return;
    }
    if (op == "desktop-visible") {
        if (!isManager) { deny("非当前管理页面"); return; }
        Json next = g_desktopSettings;
        next["visible"] = arg(0).asBool(false);
        if (!StoreDesktopSettings(next)) { deny("无法保存桌面配置"); return; }
        ApplyAll();
        Json st = BuildStatusJson(); st["ok"] = true; reply(st);
        return;
    }
    if (op == "display-select") {
        if (!isManager) { deny("非当前管理页面"); return; }
        auto ds = EnumerateDisplays();
        const auto& idxArg = arg(0);
        if (!idxArg.isNumber() || !std::isfinite(idxArg.n) || std::floor(idxArg.n) != idxArg.n) {
            deny("显示器已不可用");
            return;
        }
        int idx = idxArg.asInt(-1);
        if (idx < 0 || idx > static_cast<int>(ds.size())) { deny("显示器已不可用"); return; }
        Json next = g_desktopSettings;
        next["monitor"] = idx;
        if (!StoreDesktopSettings(next)) { deny("无法保存桌面配置"); return; }
        ApplyAll();
        Json st = BuildStatusJson(); st["ok"] = true; reply(st);
        return;
    }
    if (op == "dashboard-page") {
        if (!isManager) { deny("非当前管理页面"); return; }
        const auto& pageArg = arg(0);
        if (!pageArg.isNumber() || !std::isfinite(pageArg.n) || std::floor(pageArg.n) != pageArg.n) {
            deny("无效页面");
            return;
        }
        int page = pageArg.asInt(0);
        if (page != 1 && page != 2) { deny("无效页面"); return; }
        Json next = g_desktopSettings;
        next["page"] = page;
        if (!StoreDesktopSettings(next)) { deny("无法保存桌面配置"); return; }
        ApplyAll();
        Json st = BuildStatusJson(); st["ok"] = true; reply(st);
        return;
    }
    if (op == "layout-save") {
        if (!isManager) { deny("非当前管理页面"); return; }
        reply(WriteLayoutFromRenderer(arg(0)));
        return;
    }

    // --- Direct Editing & Reference Mode ---
    if (op == "ui-reference") {
        if (!isManager) { deny("非当前管理页面"); return; }
        const auto& val = arg(0);
        if (!val.isObject()) { deny("参考模式参数无效"); return; }
        std::string mode = "ghost";
        if (val.has("mode")) {
            if (!val.get("mode").isString()) { deny("参考模式无效"); return; }
            mode = val.get("mode").s;
            if (mode != "ghost" && mode != "normal" && mode != "hidden") {
                deny("参考模式无效");
                return;
            }
        }
        if (val.has("gestureActive") && !val.get("gestureActive").isBool()) {
            deny("现场手势状态无效");
            return;
        }
        if (val.has("regions") && !val.get("regions").isArray()) {
            deny("现场布局区域无效");
            return;
        }
        bool active = val.get("active").asBool(false);

        std::vector<RECT> regions = g_directRegions;
        if (val.has("regions") && val.get("regions").isArray()) {
            regions.clear();
            const auto& arr = val.get("regions").a;
            for (size_t i = 0; i < arr.size() && regions.size() < 64; ++i) {
                const auto& row = arr[i];
                double rx = row.get("x").asNum(0), ry = row.get("y").asNum(0);
                double rw = row.has("width") ? row.get("width").asNum(0) : row.get("w").asNum(0);
                double rh = row.has("height") ? row.get("height").asNum(0) : row.get("h").asNum(0);
                if (std::isfinite(rx) && std::isfinite(ry) && std::isfinite(rw) && std::isfinite(rh) &&
                    rw > 0 && rh > 0 && rw < 32768 && rh < 32768 && std::fabs(rx) < 32768 && std::fabs(ry) < 32768) {
                    regions.push_back({static_cast<LONG>(std::lround(rx)), static_cast<LONG>(std::lround(ry)),
                                       static_cast<LONG>(std::lround(rx + rw)), static_cast<LONG>(std::lround(ry + rh))});
                }
            }
        }
        if (!active || val.get("explicit").asBool(false)) g_referenceSuppressed = false;
        bool direct = active && mode == "normal" && !g_referenceSuppressed;
        bool returnFocus = g_directEditor.active && !direct && !g_closeBusy && !g_closingManager && !g_quitting && !IsMgrMinimized();
        bool enterFocus = !g_directEditor.active && direct && !g_closeBusy && !g_closingManager && !g_quitting && !IsMgrMinimized();
        g_directRegions = std::move(regions);
        g_referenceGestureActive = val.get("gestureActive").asBool(false);
        g_reference = {active, IsMgrMinimized(), mode};
        if (!direct) { g_referenceGestureActive = false; g_sceneDragging = false; }
        ApplyAll();
        if (enterFocus && SceneInteractive() && !g_testMode) {
            g_referenceInteracting = true;
            SetHudInputCapture(true);
            FocusHudForDirectEdit();
            PublishAll();
        }
        if (returnFocus && IsMgrAlive() && !g_testMode) {
            ShowAndActivateManager();
        }
        Json st = BuildStatusJson(); st["ok"] = true; reply(st);
        return;
    }
    if (op == "scene-dragging") {
        if (isManager) { deny("非当前现场页面"); return; }
        bool dragging = arg(0).asBool(false);
        if (dragging && !SceneInteractive()) { deny("现场编辑当前不可用"); return; }
        if (arg(1).isArray()) {
            g_directRegions.clear();
            const auto& arr = arg(1).a;
            for (size_t i = 0; i < arr.size() && g_directRegions.size() < 64; ++i) {
                const auto& row = arr[i];
                double rx = row.get("x").asNum(0), ry = row.get("y").asNum(0);
                double rw = row.has("width") ? row.get("width").asNum(0) : row.get("w").asNum(0);
                double rh = row.has("height") ? row.get("height").asNum(0) : row.get("h").asNum(0);
                if (std::isfinite(rx) && std::isfinite(ry) && std::isfinite(rw) && std::isfinite(rh) &&
                    rw > 0 && rh > 0 && rw < 32768 && rh < 32768 && std::fabs(rx) < 32768 && std::fabs(ry) < 32768) {
                    g_directRegions.push_back({static_cast<LONG>(std::lround(rx)), static_cast<LONG>(std::lround(ry)),
                                               static_cast<LONG>(std::lround(rx + rw)), static_cast<LONG>(std::lround(ry + rh))});
                }
            }
        }
        g_sceneDragging = dragging;
        if (!dragging) { g_referenceGestureActive = false; g_directLayoutKey.clear(); }
        ApplyAll();
        Json r = Json::object(); r["ok"] = true; r["directEditor"] = DirectEditorJson(); reply(r);
        return;
    }
    if (op == "scene-input-capture") {
        if (isManager) { deny("非当前现场页面"); return; }
        SetHudInputCapture(SceneInteractive());
        Json r = Json::object(); r["ok"] = true; r["captured"] = g_sceneInputCaptured; r["interactive"] = SceneInteractive(); reply(r);
        return;
    }
    if (op == "reference-interaction") {
        if (isManager) { deny("非当前现场页面"); return; }
        bool active = arg(0).asBool(false);
        if (!active) {
            bool wasInteracting = g_referenceInteracting;
            g_referenceInteracting = false;
            if (wasInteracting && !g_testMode) ReleaseHudForegroundFocus();
            PublishAll();
            Json r = Json::object(); r["ok"] = true; reply(r);
            return;
        }
        if (!SceneInteractive() || !g_sceneInputCaptured) { deny("现场编辑当前不可用"); return; }
        g_referenceInteracting = true;
        FocusHudForDirectEdit();
        PublishAll();
        Json r = Json::object(); r["ok"] = true; reply(r);
        return;
    }
    if (op == "scene-input-diagnostics") {
        Json r = Json::object();
        r["ok"] = true; r["epoch"] = g_controlSession;
        r["counts"] = Json::object(); r["events"] = Json::array();
        Json st = Json::object();
        st["reference"] = ReferenceJson(false);
        st["directEditor"] = DirectEditorJson();
        st["sceneInputCaptured"] = g_sceneInputCaptured;
        st["referenceInteracting"] = g_referenceInteracting;
        st["sceneDragging"] = g_sceneDragging;
        r["state"] = std::move(st);
        reply(r);
        return;
    }

    // --- Shortcuts ---
    if (op == "shortcuts-get" || op == "layout-shortcut-get") {
        if (!isManager) { deny("非当前管理页面"); return; }
        reply(op == "shortcuts-get" ? g_hotkeys.stateJson() : g_hotkeys.legacyLayoutStateJson());
        return;
    }
    if (op == "shortcuts-recording" || op == "layout-shortcut-recording") {
        if (!isManager) { deny("非当前管理页面"); return; }
        bool eligible = IsMgrAlive() && (g_testMode || IsMgrFocused()) && !IsMgrMinimized() && !g_closeBusy && !g_closingManager && !g_quitting;
        Json r = g_hotkeys.setRecording(arg(0).asBool(false), eligible);
        g_tray.setTooltipSuffix(g_hotkeys.editTooltip());
        PublishAll();
        reply(op == "shortcuts-recording" ? r : g_hotkeys.legacyLayoutStateJson());
        return;
    }
    if (op == "shortcut-set" || op == "layout-shortcut-set") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string scId = (op == "shortcut-set") ? arg(0).asStr() : "layout";
        Json scVal = (op == "shortcut-set") ? arg(1) : arg(0);
        Json r = g_hotkeys.setShortcut(scId, scVal, [](const std::string& field, const Json& val, std::string& err) {
            Json next = g_desktopSettings;
            next[field] = val;
            if (!StoreDesktopSettings(next)) { err = "无法写入桌面配置"; return false; }
            return true;
        });
        g_tray.setTooltipSuffix(g_hotkeys.editTooltip());
        PublishAll();
        reply(r);
        return;
    }

    // --- Wheel Faces ---
    if (op == "wheel-list") {
        if (!isManager) { deny("非当前管理页面"); return; }
        if (!SpawnDetachedThread([replyFn] {
                Json res = g_wheelStore.list();
                if (replyFn) replyFn(res);
            })) {
            deny("无法启动后台任务");
        }
        return;
    }
    if (op == "wheel-download") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string faceId = arg(0).asStr();
        if (!SpawnDetachedThread([faceId, replyFn] {
                Json res = g_wheelStore.downloadAndInstall(faceId);
                PostUiTask([res, replyFn, faceId] {
                    if (res.get("ok").asBool(false)) {
                        NotifyWheelResourcesImmediate(faceId);
                    }
                    if (replyFn) replyFn(res);
                });
            })) {
            deny("无法启动下载任务");
        }
        return;
    }

    // --- Component Plugins (zero-drift catalog via HUD ComponentRuntime/ComponentBuiltins!) ---
    if (op == "components-catalog") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string err;
        Json snap = g_compHost.readSnapshot(err);
        if (!err.empty()) {
            ExecJs(g_hudWv, "window.__sroCatalogCompute ? window.__sroCatalogCompute(null, [], null) : {components:[],error:'未就绪'}",
                   [replyFn, err](bool ok, std::string res) {
                       Json j = Json::object();
                       if (ok) JsonParser::parse(res, j);
                       j["revision"] = nullptr;
                       j["error"] = err;
                       if (replyFn) replyFn(j);
                   });
            return;
        }
        auto packs = g_compHost.readPackages(snap, err);
        Json pkArr = Json::array();
        for (const auto& p : packs) pkArr.a.push_back(p);
        std::string js = "window.__sroCatalogCompute(" + snap.dump() + "," + pkArr.dump() + ",null)";
        ExecJs(g_hudWv, js, [replyFn](bool ok, std::string res) {
            Json j = Json::object();
            if (ok && JsonParser::parse(res, j) && j.isObject()) {
                if (replyFn) replyFn(j);
            } else {
                Json f = Json::object(); f["components"] = Json::array(); f["error"] = "组件目录尚未初始化";
                if (replyFn) replyFn(f);
            }
        });
        return;
    }
    if (op == "components-apply") {
        if (!isManager) { deny("非当前管理页面"); return; }
        bool expected = false;
        if (!g_moduleOpBusy.compare_exchange_strong(expected, true)) {
            deny("另一项组件或更新操作正在进行");
            return;
        }
        Json req = arg(0);
        if (!SpawnDetachedThread([req, replyFn] {
            struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{g_moduleOpBusy};
            auto finish = [&](const Json& r) { if (replyFn) replyFn(r); };
            std::string err;
            Json snap = g_compHost.readSnapshot(err);
            if (!err.empty() || !req.isObject() || req.get("revision").asStr() != snap.get("revision").asStr()) {
                Json r = Json::object(); r["ok"] = false;
                r["error"] = !err.empty() ? err : "组件选择已变化，请重新载入后应用";
                finish(r);
                return;
            }
            auto packs = g_compHost.readPackages(snap, err);
            Json pkArr = Json::array();
            for (const auto& p : packs) pkArr.a.push_back(p);
            std::string vRes;
            Json vJson;
            if (!ExecJsOnUiAndWait(&g_hudWv, "window.__sroCatalogCompute(null," + pkArr.dump() + "," + req.get("selection").dump() + ")", vRes, 4000) ||
                !JsonParser::parse(vRes, vJson) || !vJson.get("ok").asBool(false)) {
                Json r = Json::object(); r["ok"] = false; r["error"] = vJson.get("error").asStr("组件选择无效");
                finish(r);
                return;
            }
            Json prepVal;
            if (!CallJsAsyncOnUiAndWait(true, &g_mgrWv, "async () => !!(await window.OverlayManager?.prepareUpdate?.())", prepVal, 6000) ||
                !prepVal.asBool(false)) {
                Json r = Json::object(); r["ok"] = false; r["error"] = "请先完成并保存当前编辑";
                finish(r);
                return;
            }
            Json nextSnap;
            if (!g_compHost.writeSelection(snap, vJson.get("selection"), nextSnap, err)) {
                Json r = Json::object(); r["ok"] = false; r["error"] = err;
                finish(r);
                return;
            }
            if (!ReloadHudAndVerifyFromWorker(nextSnap.get("revision").asStr(), err)) {
                std::string rerr;
                g_compHost.restoreSnapshot(snap, nextSnap.get("revision").asStr(), rerr);
                std::string ign;
                ReloadHudAndVerifyFromWorker(snap.get("revision").asStr(), ign);
                Json r = Json::object(); r["ok"] = false; r["error"] = "组件未能载入，已恢复原组合：" + err;
                finish(r);
                return;
            }
            std::string catStr;
            Json catJson;
            ExecJsOnUiAndWait(&g_hudWv, "window.__sroCatalogCompute(" + nextSnap.dump() + "," + pkArr.dump() + ",null)", catStr, 4000);
            JsonParser::parse(catStr, catJson);
            Json r = Json::object(); r["ok"] = true; r["catalog"] = catJson;
            finish(r);
        })) {
            g_moduleOpBusy = false;
            deny("无法启动后台任务");
        }
        return;
    }

    // --- Updates ---
    if (op == "updates-state") {
        if (!isManager) { deny("非当前管理页面"); return; }
        Json r = Json::object(); r["ok"] = true; r["state"] = g_updateService.snapshot();
        reply(r);
        return;
    }
    if (op == "updates-check") {
        if (!isManager) { deny("非当前管理页面"); return; }
        if (!SpawnDetachedThread([replyFn] {
            Json res = g_updateService.check(true);
            if (replyFn) replyFn(res);
        })) {
            deny("无法启动检查更新任务");
        }
        return;
    }
    if (op == "updates-download") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string kind = arg(0).asStr();
        if (!SpawnDetachedThread([replyFn, kind] {
                Json res = g_updateService.download(kind);
                if (replyFn) replyFn(res);
            })) {
            deny("无法启动下载任务");
        }
        return;
    }
    if (op == "updates-import") {
        if (!isManager) { deny("非当前管理页面"); return; }
        if (g_testMode) { Json r = Json::object(); r["ok"] = true; r["cancelled"] = true; reply(r); return; }
        bool expected = false;
        if (!g_importDialogOpen.compare_exchange_strong(expected, true)) {
            Json r = Json::object(); r["ok"] = true; r["cancelled"] = true; reply(r);
            return;
        }
        // Run GetOpenFileNameW on a dedicated STA thread so the main HUD/Tray UI pump never freezes while user browses files
        if (!SpawnDetachedThread([replyFn] {
                struct ImportGuard { std::atomic<bool>& f; ~ImportGuard() { f = false; } } guard{g_importDialogOpen};
                CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                wchar_t fileBuf[MAX_PATH * 4]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = nullptr;
                ofn.lpstrFilter = L"扩展包 JSON (*.json)\0*.json\0";
                ofn.lpstrFile = fileBuf;
                ofn.nMaxFile = ARRAYSIZE(fileBuf);
                ofn.lpstrTitle = L"导入算法、组件或盘面包";
                ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
                BOOL picked = GetOpenFileNameW(&ofn);
                CoUninitialize();
                if (!picked || g_quitting) {
                    Json r = Json::object(); r["ok"] = true; r["cancelled"] = true;
                    if (replyFn) replyFn(r);
                    return;
                }
                std::wstring path(fileBuf);
                Json res = g_updateService.inspectLocal(path);
                if (replyFn) replyFn(res);
            })) {
            g_importDialogOpen = false;
            deny("无法打开文件选择窗口");
        }
        return;
    }
    if (op == "updates-apply" || op == "updates-clear" || op == "updates-install") {
        if (!isManager) { deny("非当前管理页面"); return; }
        bool expected = false;
        if (!g_moduleOpBusy.compare_exchange_strong(expected, true)) {
            deny("另一项组件或更新操作正在进行");
            return;
        }
        if (!SpawnDetachedThread([replyFn, op] {
            struct BusyGuard { std::atomic<bool>& b; ~BusyGuard() { b = false; } } guard{g_moduleOpBusy};
            auto beforeApply = []() {
                Json val;
                if (!CallJsAsyncOnUiAndWait(true, &g_mgrWv, "async () => !!(await window.OverlayManager?.prepareUpdate?.())", val, 6000)) {
                    return !IsMgrAlive();
                }
                return val.asBool(false);
            };
            auto validateSel = [](const Json& sel, const std::vector<Json>& packs) {
                Json pkArr = Json::array();
                for (const auto& p : packs) pkArr.a.push_back(p);
                std::string out;
                Json j = Json::object();
                if (ExecJsOnUiAndWait(&g_hudWv, "window.__sroCatalogCompute(null," + pkArr.dump() + "," + sel.dump() + ")", out, 4000)) {
                    JsonParser::parse(out, j);
                }
                return j;
            };
            Json res;
            if (op == "updates-apply") res = g_updateService.applyPending(beforeApply, ReloadHudAndVerifyFromWorker, validateSel);
            else if (op == "updates-clear") res = g_updateService.clearModules(beforeApply, ReloadHudAndVerifyFromWorker);
            else res = g_updateService.install(beforeApply, [] { PostUiTask([] { PostMessageW(g_hudWnd, WM_EXIT_APP, 0, 0); }); });
            if (replyFn) replyFn(res);
        })) {
            g_moduleOpBusy = false;
            deny("无法启动后台任务");
        }
        return;
    }
    if (op == "updates-release") {
        if (!isManager) { deny("非当前管理页面"); return; }
        std::string url = g_updateService.releaseUrl();
        if (url.rfind("https://github.com/", 0) != 0) { deny("发布说明暂不可用，请稍后重试"); return; }
        if (!g_testMode) ShellExecuteW(nullptr, L"open", Utf8ToWide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        Json r = Json::object(); r["ok"] = true; reply(r);
        return;
    }

    // --- VR ---
    if (op == "vr-configure") {
        if (!isManager) { deny("非当前管理页面"); return; }
        const auto& input = arg(0);
        std::string mode = input.get("mode").asStr();
        if (mode != "off" && mode != "openxr" && mode != "steamvr") { deny("请选择 VR 显示模式。"); return; }
        if (mode != "off" && !VrManager::ValidVrPlacement(input)) { deny("请输入有效的 VR 位置、宽度和朝向。"); return; }
        Json prev = VrManager::NormalizeVr(g_desktopSettings.get("vr"));
        Json next = VrManager::NormalizeVr(input);
        if (next.get("mode").asStr() != "off" && !g_vrManager.isInstalled()) { deny("缺少 VR 运行组件。"); return; }
        std::string err;
        bool switched = prev.get("mode").asStr() != next.get("mode").asStr();
        if (switched && !g_testMode) {
            if (!g_vrManager.registerOpenXr(next.get("mode").asStr() == "openxr", err)) { deny(err); return; }
        }
        Json ds = g_desktopSettings;
        ds["vr"] = next;
        if (!StoreDesktopSettings(ds)) {
            if (switched && !g_testMode) { std::string ign; g_vrManager.registerOpenXr(prev.get("mode").asStr() == "openxr", ign); }
            deny("未能保存 VR 设置，请检查安装目录及 Windows 权限。");
            return;
        }
        g_vrManager.configure(next);
        ApplyAll();
        Json r = Json::object();
        r["ok"] = true;
        r["vr"] = g_vrManager.stateJson();
        r["restart"] = switched && next.get("mode").asStr() == "openxr";
        reply(r);
        return;
    }
    if (op == "vr-reanchor") {
        if (!isManager || !g_vrManager.reanchor()) { deny("当前无法重新固定 HUD。"); return; }
        Json r = Json::object(); r["ok"] = true; r["vr"] = g_vrManager.stateJson(); reply(r);
        return;
    }

    // --- FH6 ---
    if (op == "fh6-relay-state") {
        if (!isManager) { reply(Json(nullptr)); return; }
        Json settingsCopy = g_desktopSettings;
        if (!SpawnDetachedThread([replyFn, settingsCopy] {
            Json st = g_fh6Manager.getRelayState(settingsCopy);
            if (replyFn) replyFn(st);
        })) {
            deny("无法读取 FH6 状态");
        }
        return;
    }
    if (op == "fh6-relay-configure") {
        if (!isManager) { deny("非当前管理页面"); return; }
        Json settingsCopy = g_desktopSettings;
        Json inputCopy = arg(0);
        if (!SpawnDetachedThread([replyFn, settingsCopy, inputCopy] {
            Json res = g_fh6Manager.configureRelay(settingsCopy, inputCopy);
            if (replyFn) replyFn(res);
        })) {
            deny("无法保存 FH6 转发设置");
        }
        return;
    }
    if (op == "fh6-capture-state") {
        if (!isManager) { reply(Json(nullptr)); return; }
        reply(g_fh6Manager.getCaptureState());
        return;
    }
    if (op == "fh6-capture-configure") {
        if (!isManager) { deny("非当前管理页面"); return; }
        Json settingsCopy = g_desktopSettings;
        Json inputCopy = arg(0);
        if (!SpawnDetachedThread([replyFn, settingsCopy, inputCopy] {
            Json res = g_fh6Manager.configureCapture(settingsCopy, inputCopy);
            if (replyFn) replyFn(res);
        })) {
            deny("无法启动 FH6 旁路配置");
        }
        return;
    }

    deny("未知桌面指令：" + op);
}

// ============================================================================
// WebView2 Event Handlers (with proper COM refcounting & NewWindowRequested!)
// ============================================================================
class WebMsgHandler : public ICoreWebView2WebMessageReceivedEventHandler {
    std::atomic<ULONG> ref_{1};
    bool isMgr_;
    uint64_t epoch_;
public:
    explicit WebMsgHandler(bool isMgr, uint64_t epoch = 0) : isMgr_(isMgr), epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        if (g_quitting || (!isMgr_ && epoch_ != g_wvEpoch)) return S_OK;
        LPWSTR srcW = nullptr;
        if (FAILED(args->get_Source(&srcW)) || !srcW) return S_OK;
        std::string src = WideToUtf8(srcW);
        CoTaskMemFree(srcW);
        std::string baseNoSlash = (!g_baseUrl.empty() && g_baseUrl.back() == '/')
            ? g_baseUrl.substr(0, g_baseUrl.size() - 1) : g_baseUrl;
        if (src != baseNoSlash && src.rfind(g_baseUrl, 0) != 0) return S_OK;

        LPWSTR json = nullptr;
        if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json) {
            std::string utf8 = WideToUtf8(json);
            CoTaskMemFree(json);
            Json msg;
            if (JsonParser::parse(utf8, msg) && msg.isObject()) {
                int64_t id = msg.get("id").asInt64(0);
                ReplyFn rfn;
                if (id > 0) {
                    bool mgrFlag = isMgr_;
                    rfn = [mgrFlag, id](const Json& data) {
                        PostUiTask([mgrFlag, id, data] {
                            ICoreWebView2* target = mgrFlag ? g_mgrWv : g_hudWv;
                            if (target) ReplyWebMessage(target, id, data);
                        });
                    };
                }
                HandleWebMessage(isMgr_, msg, std::move(rfn));
            }
        }
        return S_OK;
    }
};

bool IsManagerUrl(const std::string& uri) {
    if (uri.rfind(g_managerUrl, 0) != 0) return false;
    if (uri.size() == g_managerUrl.size()) return true;
    char next = uri[g_managerUrl.size()];
    return next == '?' || next == '#';
}

class NavStartHandler : public ICoreWebView2NavigationStartingEventHandler {
    std::atomic<ULONG> ref_{1};
    bool isMgr_;
    uint64_t epoch_;
public:
    explicit NavStartHandler(bool isMgr, uint64_t epoch = 0) : isMgr_(isMgr), epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NavigationStartingEventHandler) {
            *ppv = static_cast<ICoreWebView2NavigationStartingEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) override {
        if (g_quitting || (!isMgr_ && epoch_ != g_wvEpoch)) return S_OK;
        LPWSTR uriW = nullptr;
        if (SUCCEEDED(args->get_Uri(&uriW)) && uriW) {
            std::string uri = WideToUtf8(uriW);
            CoTaskMemFree(uriW);
            if (isMgr_) {
                if (!IsManagerUrl(uri) && uri != "about:blank") {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                StopShortcutRecordingAndSync(true);
            } else {
                if (uri.rfind(g_baseUrl, 0) != 0 && uri != "about:blank") {
                    args->put_Cancel(TRUE);
                    return S_OK;
                }
                g_hudNavigating = true;
                g_hudPaused = false;
                UpdateVrGate();
                g_lastVrDemand = -2;
                g_vrManager.pause();
                SetHudInputCapture(false);
                g_tray.invalidate();
                SyncNativeTrayPollTimer();
            }
        }
        return S_OK;
    }
};

class FrameNavStartHandler : public ICoreWebView2NavigationStartingEventHandler {
    std::atomic<ULONG> ref_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NavigationStartingEventHandler) {
            *ppv = static_cast<ICoreWebView2NavigationStartingEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) override {
        LPWSTR uriW = nullptr;
        if (SUCCEEDED(args->get_Uri(&uriW)) && uriW) {
            std::string uri = WideToUtf8(uriW);
            CoTaskMemFree(uriW);
            std::string localhostBase = "http://localhost:" + std::to_string(g_bridgePort) + "/";
            if (uri != "about:blank" && uri.rfind(g_baseUrl, 0) != 0 && uri.rfind(localhostBase, 0) != 0) {
                args->put_Cancel(TRUE);
            }
        }
        return S_OK;
    }
};

void RecreateWebViewEnvironment();

class ProcessFailedHandler : public ICoreWebView2ProcessFailedEventHandler {
    std::atomic<ULONG> ref_{1};
    bool isMgr_;
    uint64_t epoch_;
public:
    explicit ProcessFailedHandler(bool isMgr, uint64_t epoch = 0) : isMgr_(isMgr), epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2ProcessFailedEventHandler) {
            *ppv = static_cast<ICoreWebView2ProcessFailedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) override {
        if (g_quitting || (!isMgr_ && epoch_ != g_wvEpoch)) return S_OK;
        COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED;
        if (args) args->get_ProcessFailedKind(&kind);
        ReportError(std::string("WebView2 ProcessFailed (mgr=") + (isMgr_ ? "1" : "0") + ", kind=" + std::to_string(static_cast<int>(kind)) + ")");
        if (isMgr_) {
            StopShortcutRecordingAndSync(true);
            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) {
                if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
            }
            return S_OK;
        }
        if (g_wvState == WvState::Destroying) return S_OK;
        g_hudNavigating = true;
        g_hudPaused = false;
        UpdateVrGate();
        g_lastVrDemand = -2;
        g_vrManager.pause();
        SetHudInputCapture(false);
        StopShortcutRecordingAndSync(true);
        g_tray.invalidate();
        if (!HasWebViewDemand()) {
            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                PostUiTask([] {
                    if (g_quitting || g_wvState == WvState::Destroying || g_wvState == WvState::Cold) return;
                    ++g_wvEpoch;
                    KillTimer(g_hudWnd, TIMER_IDLE_SUSPEND); g_idleSuspendArmed = false;
                    KillTimer(g_hudWnd, TIMER_IDLE_ACK);
                    KillTimer(g_hudWnd, TIMER_IDLE_DESTROY);
                    KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
                    CancelAsyncCalls(false);
                    ClearMgrCreating(false);
                    if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
                    if (g_mgrWv) { g_mgrWv->Release(); g_mgrWv = nullptr; }
                    if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
                    if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
                    if (g_hudWv) { g_hudWv->Release(); g_hudWv = nullptr; }
                    if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
                    g_wvBrowserPid = 0;
                    g_wvState = WvState::Cold;
                    g_wvNativeSuspended = false;
                    g_trySuspendInFlight = false;
                    g_hudPaused = false;
                    g_hudNavigating = false;
                    g_loadedRevision = -1;
                    g_hudCtrlVisible = false;
                    g_hudWindowShown = false;
                    g_hudVisibleStyle = false;
                    g_hudPresentationApplied = false;
                    g_hudPowerMode = "cold";
                    if (!g_testMode && g_hudWnd) ShowWindow(g_hudWnd, SW_HIDE);
                    ApplyAll();
                });
            } else {
                PostUiTask([] {
                    if (!g_quitting && g_wvState != WvState::Cold && g_wvState != WvState::Destroying && !HasWebViewDemand()) {
                        BeginDestroyWebView();
                    }
                });
            }
            return S_OK;
        }
        if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
            PostUiTask([] { RecreateWebViewEnvironment(); });
        } else {
            g_loadedRevision = -1;
            if (g_hudWnd) SetTimer(g_hudWnd, TIMER_HUD_RECOVERY, 600, nullptr);
        }
        return S_OK;
    }
};

class NavCompleteHandler : public ICoreWebView2NavigationCompletedEventHandler {
    std::atomic<ULONG> ref_{1};
    bool isMgr_;
    uint64_t epoch_;
public:
    explicit NavCompleteHandler(bool isMgr, uint64_t epoch = 0) : isMgr_(isMgr), epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NavigationCompletedEventHandler) {
            *ppv = static_cast<ICoreWebView2NavigationCompletedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) override {
        if (g_quitting) return S_OK;
        BOOL ok = FALSE;
        args->get_IsSuccess(&ok);
        if (isMgr_) {
            g_lastManagerState.clear();
            ApplyAll();
            SendWebEvent(sender, "updates-state", g_updateService.snapshot());
            SendWebEvent(sender, "fh6-capture-state", g_fh6Manager.getCaptureState());
            return S_OK;
        }
        if (epoch_ != g_wvEpoch) return S_OK;
        if (ok) {
            KillTimer(g_hudWnd, TIMER_HUD_RECOVERY);
            KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
            g_reloadAttempts = 0;
            g_hudNavigating = false;
            if (g_wvState == WvState::Creating) g_wvState = WvState::Active;
            g_hudPowerMode = g_hudPaused ? "pause" : "active";
            g_navCompletedEpoch.store(g_navEpoch.load(std::memory_order_acquire), std::memory_order_release);
            if (g_navDoneEv) SetEvent(g_navDoneEv);
            g_lastSceneKey.clear();
            g_lastPage = -1;
            g_lastHostState.clear();
            g_lastReferenceState.clear();
            g_lastVrDemand = -2;
            ApplyAll();
            PublishObsState();
        } else if (!g_quitting) {
            static constexpr UINT kDelays[] = {250, 1000, 3000, 10000};
            UINT ms = kDelays[std::min<int>(g_reloadAttempts++, 3)];
            SetTimer(g_hudWnd, TIMER_HUD_RECOVERY, ms, nullptr);
        }
        return S_OK;
    }
};

void ConfigureWebViewSettings(ICoreWebView2* wv) {
    if (!wv) return;
    ICoreWebView2Settings* s = nullptr;
    if (SUCCEEDED(wv->get_Settings(&s)) && s) {
        s->put_IsScriptEnabled(TRUE);
        s->put_IsWebMessageEnabled(TRUE);
        s->put_IsStatusBarEnabled(FALSE);
        s->put_AreDefaultContextMenusEnabled(FALSE);
        s->put_AreDevToolsEnabled(g_testMode ? TRUE : FALSE);
        s->Release();
    }
}

void CreateManagerWindowHwnd(bool activate) {
    auto ds = EnumerateDisplays();
    auto d = SelectedDisplay(ds);
    g_managerDisplayId = d.id;

    int targetW = static_cast<int>(std::lround(1440 * d.scaleFactor));
    int targetH = static_cast<int>(std::lround(960 * d.scaleFactor));
    int workW = d.physWork.right - d.physWork.left;
    int workH = d.physWork.bottom - d.physWork.top;
    targetW = std::min(targetW, std::max(600, workW - 40));
    targetH = std::min(targetH, std::max(480, workH - 40));
    int x = g_testMode ? -30000 : (d.physWork.left + (workW - targetW) / 2);
    int y = g_testMode ? -30000 : (d.physWork.top + (workH - targetH) / 2);

    DWORD exStyle = g_testMode ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) : WS_EX_APPWINDOW;
    g_mgrWnd = CreateWindowExW(
        exStyle, kMgrClass, L"SimRacingOverlay · 管理窗口",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU,
        x, y, targetW, targetH, nullptr, nullptr, g_hInst, nullptr);

    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_mgrWnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD corner = 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(g_mgrWnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    MARGINS m{0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(g_mgrWnd, &m);

    g_mgrResizable = true;
    g_mgrMaximizable = true;
    ClearMgrCreating(false);
    ShowWindow(g_mgrWnd, (activate && !g_testMode) ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    if (activate && !g_testMode) SetForegroundWindow(g_mgrWnd);
}

class DenyNewWindowHandler : public ICoreWebView2NewWindowRequestedEventHandler {
    std::atomic<ULONG> ref_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NewWindowRequestedEventHandler) {
            *ppv = static_cast<ICoreWebView2NewWindowRequestedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) override {
        args->put_Handled(TRUE);
        return S_OK;
    }
};

class ScriptRegisteredHandler : public ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler {
    std::atomic<ULONG> ref_{1};
    std::function<void(HRESULT)> cb_;
public:
    explicit ScriptRegisteredHandler(std::function<void(HRESULT)> cb) : cb_(std::move(cb)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler) {
            *ppv = static_cast<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, LPCWSTR) override {
        if (cb_) cb_(hr);
        return S_OK;
    }
};

// Controller callback for manager popup created via window.open from HUD (PRESERVES window.opener!)
class MgrPopupCtrlHandler : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::atomic<ULONG> ref_{1};
    ICoreWebView2NewWindowRequestedEventArgs* reqArgs_;
    ICoreWebView2Deferral* deferral_;
public:
    MgrPopupCtrlHandler(ICoreWebView2NewWindowRequestedEventArgs* a, ICoreWebView2Deferral* d)
        : reqArgs_(a), deferral_(d) {
        if (reqArgs_) reqArgs_->AddRef();
        if (deferral_) deferral_->AddRef();
    }
    ~MgrPopupCtrlHandler() {
        if (reqArgs_) reqArgs_->Release();
        if (deferral_) deferral_->Release();
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* controller) override {
        if (SUCCEEDED(hr) && controller && IsMgrAlive()) {
            g_mgrCtrl = controller; g_mgrCtrl->AddRef();
            g_mgrCtrl->get_CoreWebView2(&g_mgrWv);

            ICoreWebView2Controller2* c2 = nullptr;
            if (SUCCEEDED(controller->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(&c2))) && c2) {
                c2->put_DefaultBackgroundColor({255, 0x10, 0x11, 0x12});
                c2->Release();
            }
            RECT rc{}; GetClientRect(g_mgrWnd, &rc);
            g_mgrCtrl->put_Bounds(rc);
            g_mgrCtrl->put_IsVisible(TRUE);
            if (!g_testMode && IsMgrFocused()) {
                g_mgrCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            }

            if (g_mgrWv) {
                ConfigureWebViewSettings(g_mgrWv);
                EventRegistrationToken tok{};
                auto* nsH = new NavStartHandler(true); g_mgrWv->add_NavigationStarting(nsH, &tok); nsH->Release();
                auto* fnH = new FrameNavStartHandler(); g_mgrWv->add_FrameNavigationStarting(fnH, &tok); fnH->Release();
                auto* pfH = new ProcessFailedHandler(true); g_mgrWv->add_ProcessFailed(pfH, &tok); pfH->Release();
                auto* ncH = new NavCompleteHandler(true); g_mgrWv->add_NavigationCompleted(ncH, &tok); ncH->Release();
                auto* dnH = new DenyNewWindowHandler(); g_mgrWv->add_NewWindowRequested(dnH, &tok); dnH->Release();

                // RAII guard ensures COM args & deferral are ALWAYS completed and released even if callback never runs
                struct NewWinGuard {
                    ICoreWebView2NewWindowRequestedEventArgs* args = nullptr;
                    ICoreWebView2Deferral* def = nullptr;
                    bool completed = false;
                    NewWinGuard(ICoreWebView2NewWindowRequestedEventArgs* a, ICoreWebView2Deferral* d) : args(a), def(d) {
                        if (args) args->AddRef();
                        if (def) def->AddRef();
                    }
                    void finish(ICoreWebView2* wv) {
                        if (completed) return;
                        completed = true;
                        if (args) {
                            if (wv) args->put_NewWindow(wv);
                            args->put_Handled(TRUE);
                        }
                        if (def) def->Complete();
                    }
                    ~NewWinGuard() {
                        finish(nullptr);
                        if (args) args->Release();
                        if (def) def->Release();
                    }
                };
                auto guard = std::make_shared<NewWinGuard>(reqArgs_, deferral_);
                std::wstring preload = BuildPreloadScript(g_bridgePort, g_ipcServer.port(), g_ipcMgrToken, true);
                auto* srH = new ScriptRegisteredHandler([guard](HRESULT) {
                    guard->finish((g_mgrWv && IsMgrAlive()) ? g_mgrWv : nullptr);
                    if (g_mgrWv) {
                        ConfigureWebViewSettings(g_mgrWv);
                        EventRegistrationToken msgTok{};
                        auto* msgH = new WebMsgHandler(true);
                        g_mgrWv->add_WebMessageReceived(msgH, &msgTok);
                        msgH->Release();
                    }
                    g_lastManagerState.clear();
                    ApplyAll();
                });
                if (FAILED(g_mgrWv->AddScriptToExecuteOnDocumentCreated(preload.c_str(), srH))) {
                    srH->Invoke(E_FAIL, nullptr);
                }
                srH->Release();
                return S_OK;
            }
        }
        // Controller creation failed -> clean up empty manager shell window
        if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
        if (reqArgs_) reqArgs_->put_Handled(TRUE);
        if (deferral_) deferral_->Complete();
        g_lastManagerState.clear();
        ApplyAll();
        return S_OK;
    }
};

// HUD NewWindowRequested handler: allows ONLY manager.html popups and preserves window.opener!
class HudNewWindowHandler : public ICoreWebView2NewWindowRequestedEventHandler {
    std::atomic<ULONG> ref_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NewWindowRequestedEventHandler) {
            *ppv = static_cast<ICoreWebView2NewWindowRequestedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) override {
        LPWSTR uriW = nullptr;
        std::string uri;
        if (SUCCEEDED(args->get_Uri(&uriW)) && uriW) {
            uri = WideToUtf8(uriW);
            CoTaskMemFree(uriW);
        }
        if (!IsManagerUrl(uri)) {
            args->put_Handled(TRUE);
            ClearMgrCreating(true);
            return S_OK;
        }
        bool inactive = (uri.find("inactive=1") != std::string::npos);
        if (IsMgrAlive()) {
            args->put_Handled(TRUE);
            ClearMgrCreating(false);
            if (!inactive && !g_testMode) {
                ShowAndActivateManager();
            }
            return S_OK;
        }
        if (!g_wvEnv) {
            args->put_Handled(TRUE);
            ClearMgrCreating(true);
            return S_OK;
        }

        ICoreWebView2Deferral* def = nullptr;
        if (FAILED(args->GetDeferral(&def)) || !def) {
            args->put_Handled(TRUE);
            ClearMgrCreating(true);
            return S_OK;
        }
        CreateManagerWindowHwnd(!inactive);
        auto* h = new MgrPopupCtrlHandler(args, def);
        HRESULT hr = g_wvEnv->CreateCoreWebView2Controller(g_mgrWnd, h);
        h->Release();
        if (FAILED(hr)) {
            if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
            ClearMgrCreating(true);
            args->put_Handled(TRUE);
            def->Complete();
        }
        def->Release();
        return S_OK;
    }
};

class TrySuspendHandler : public ICoreWebView2TrySuspendCompletedHandler {
    std::atomic<ULONG> ref_{1};
    uint64_t epoch_;
    uint64_t seq_;
public:
    TrySuspendHandler(uint64_t epoch, uint64_t seq) : epoch_(epoch), seq_(seq) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2TrySuspendCompletedHandler) {
            *ppv = static_cast<ICoreWebView2TrySuspendCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, BOOL isSuccessful) override {
        if (g_quitting || epoch_ != g_wvEpoch) return S_OK;
        g_trySuspendInFlight = false;
        const bool okSuspended = (SUCCEEDED(hr) && isSuccessful != FALSE);
        if (seq_ != g_suspendSeq || g_wvState != WvState::Suspending || HasWebViewDemand()) {
            // Demand returned while TrySuspend was in flight: idempotently Resume + NORMAL + Active, then ApplyAll()
            if (okSuspended && g_hudWv) {
                ICoreWebView2_3* wv3 = nullptr;
                if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
                    wv3->Resume();
                    wv3->Release();
                }
            }
            if (g_hudWv) {
                ICoreWebView2_19* wv19 = nullptr;
                if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_19, reinterpret_cast<void**>(&wv19))) && wv19) {
                    wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
                    wv19->Release();
                }
            }
            g_wvNativeSuspended = false;
            g_wvState = WvState::Active;
            if (g_pendingWake.needReload) {
                g_pendingWake.needReload = false;
                g_loadedRevision = -1;
            }
            ApplyAll();
            return S_OK;
        }
        // Still idle -> settle into Suspended (never back to Active while frontend is paused!)
        g_wvState = WvState::Suspended;
        g_wvNativeSuspended = okSuspended;
        g_hudPowerMode = "release";
        SetTimer(g_hudWnd, TIMER_IDLE_DESTROY, g_idleDestroyMs, nullptr);
        SyncNativeTrayPollTimer();
        return S_OK;
    }
};

class BrowserProcessExitedHandler : public ICoreWebView2BrowserProcessExitedEventHandler {
    std::atomic<ULONG> ref_{1};
    uint64_t retiringEpoch_;
public:
    explicit BrowserProcessExitedHandler(uint64_t ep) : retiringEpoch_(ep) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2BrowserProcessExitedEventHandler) {
            *ppv = static_cast<ICoreWebView2BrowserProcessExitedEventHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2Environment*, ICoreWebView2BrowserProcessExitedEventArgs*) override {
        uint64_t ep = retiringEpoch_;
        PostUiTask([ep] { FinishDestroyWebView(ep); });
        return S_OK;
    }
};

VOID CALLBACK OnRetiringBrowserProcWait(PVOID lpParam, BOOLEAN) {
    uint64_t ep = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(lpParam));
    PostUiTask([ep] { FinishDestroyWebView(ep); });
}

class HudCtrlHandler : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::atomic<ULONG> ref_{1};
    uint64_t epoch_;
public:
    explicit HudCtrlHandler(uint64_t epoch) : epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* controller) override {
        if (g_quitting || epoch_ != g_wvEpoch) {
            if (controller) controller->Close();
            return S_OK;
        }
        if (FAILED(hr) || !controller) {
            HandleWebViewCreateFailure(epoch_, FAILED(hr) ? hr : E_FAIL);
            return S_OK;
        }
        g_hudCtrl = controller; g_hudCtrl->AddRef();
        g_hudCtrl->get_CoreWebView2(&g_hudWv);
        if (!g_hudWv) {
            HandleWebViewCreateFailure(epoch_, E_FAIL);
            return S_OK;
        }
        KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
        g_wvCreateFailures = 0;
        g_nextWvCreateRetryMs = 0.0;

        UINT32 bpid = 0;
        if (SUCCEEDED(g_hudWv->get_BrowserProcessId(&bpid))) g_wvBrowserPid = static_cast<DWORD>(bpid);

        ICoreWebView2Controller2* c2 = nullptr;
        if (SUCCEEDED(controller->QueryInterface(IID_ICoreWebView2Controller2, reinterpret_cast<void**>(&c2))) && c2) {
            c2->put_DefaultBackgroundColor({0, 0, 0, 0});
            c2->Release();
        }
        RECT rc{}; GetClientRect(g_hudWnd, &rc);
        g_hudCtrl->put_Bounds(rc);
        // Start invisible; ApplyAll() Stage 3 flips to TRUE once Active and demanded
        g_hudCtrl->put_IsVisible(FALSE);
        g_hudCtrlVisible = false;

        ConfigureWebViewSettings(g_hudWv);
        EventRegistrationToken tok{};
        auto* msgH = new WebMsgHandler(false, epoch_); g_hudWv->add_WebMessageReceived(msgH, &tok); msgH->Release();
        auto* nsH = new NavStartHandler(false, epoch_); g_hudWv->add_NavigationStarting(nsH, &tok); nsH->Release();
        auto* fnH = new FrameNavStartHandler(); g_hudWv->add_FrameNavigationStarting(fnH, &tok); fnH->Release();
        auto* pfH = new ProcessFailedHandler(false, epoch_); g_hudWv->add_ProcessFailed(pfH, &tok); pfH->Release();
        auto* ncH = new NavCompleteHandler(false, epoch_); g_hudWv->add_NavigationCompleted(ncH, &tok); ncH->Release();
        auto* nwH = new HudNewWindowHandler(); g_hudWv->add_NewWindowRequested(nwH, &tok); nwH->Release();

        // Wait for preload script registration BEFORE navigating HUD!
        std::wstring preload = BuildPreloadScript(g_bridgePort, g_ipcServer.port(), g_ipcHudToken, false);
        uint64_t ep = epoch_;
        auto* srH = new ScriptRegisteredHandler([ep](HRESULT) {
            if (!g_quitting && ep == g_wvEpoch) ApplyAll();
        });
        if (FAILED(g_hudWv->AddScriptToExecuteOnDocumentCreated(preload.c_str(), srH))) {
            if (!g_quitting && ep == g_wvEpoch) ApplyAll();
        }
        srH->Release();
        return S_OK;
    }
};

class EnvHandler : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    std::atomic<ULONG> ref_{1};
    uint64_t epoch_;
public:
    explicit EnvHandler(uint64_t epoch) : epoch_(epoch) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (g_quitting || epoch_ != g_wvEpoch) return S_OK;
        if (FAILED(hr) || !env) {
            HandleWebViewCreateFailure(epoch_, FAILED(hr) ? hr : E_FAIL);
            return S_OK;
        }
        g_wvEnv = env; g_wvEnv->AddRef();
        if (g_hudWnd) {
            auto* h = new HudCtrlHandler(epoch_);
            HRESULT chr = g_wvEnv->CreateCoreWebView2Controller(g_hudWnd, h);
            h->Release();
            if (FAILED(chr)) {
                HandleWebViewCreateFailure(epoch_, chr);
            }
        }
        return S_OK;
    }
};

void CleanupRetiringWebView() {
    if (g_hudWnd && IsWindow(g_hudWnd)) KillTimer(g_hudWnd, TIMER_WV_DESTROY_TIMEOUT);
    if (g_retiringWaitObj) {
        UnregisterWaitEx(g_retiringWaitObj, INVALID_HANDLE_VALUE);
        g_retiringWaitObj = nullptr;
    }
    if (g_retiringEnv) {
        if (g_retiringHasToken) {
            g_retiringEnv->remove_BrowserProcessExited(g_retiringExitToken);
            g_retiringHasToken = false;
        }
        g_retiringEnv->Release();
        g_retiringEnv = nullptr;
    }
    if (g_retiringBrowserProc) {
        CloseHandle(g_retiringBrowserProc);
        g_retiringBrowserProc = nullptr;
    }
}

void HandleWebViewCreateFailure(uint64_t epoch, HRESULT hr) {
    if (g_quitting || epoch != g_wvEpoch) return;
    ReportError("WebView2 creation failed: hr=" + std::to_string(hr));
    if (g_hudWnd && IsWindow(g_hudWnd)) KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
    if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
    if (g_hudWv) { g_hudWv->Release(); g_hudWv = nullptr; }
    if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
    g_wvBrowserPid = 0;
    ++g_wvEpoch;
    g_wvState = WvState::Cold;
    g_wvNativeSuspended = false;
    g_trySuspendInFlight = false;
    g_hudNavigating = false;
    g_hudPaused = false;
    g_hudCtrlVisible = false;
    g_loadedRevision = -1;
    g_hudPowerMode = "cold";
    g_pendingWake.wantManager = false;
    ClearMgrCreating(false);

    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && !g_testMode && !g_wvMissingPrompted) {
        g_wvMissingPrompted = true;
        int btn = MessageBoxW(
            nullptr,
            L"未检测到可用的 Microsoft Edge WebView2 运行时。\n\n是否现在打开微软官方下载页面安装 WebView2？",
            L"SimRacingOverlay", MB_YESNO | MB_ICONERROR);
        if (btn == IDYES) {
            ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/",
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    static constexpr UINT kBackoff[] = {1000, 3000, 10000, 30000};
    UINT delay = kBackoff[std::min(g_wvCreateFailures++, 3)];
    g_nextWvCreateRetryMs = NowMonotonicMs() + static_cast<double>(delay);
    if (HasWebViewDemand() && g_hudWnd && IsWindow(g_hudWnd)) {
        SetTimer(g_hudWnd, TIMER_WV_CREATE_RETRY, delay, nullptr);
    }
    UpdateVrGate();
    SyncNativeTrayPollTimer();
}

void StartWebViewCreation(bool userInitiated) {
    if (g_quitting || g_wvState != WvState::Cold) return;
    if (userInitiated) {
        ResetWvCreateBackoff();
    } else {
        double now = NowMonotonicMs();
        if (now < g_nextWvCreateRetryMs) {
            UINT rem = static_cast<UINT>(std::max(100.0, g_nextWvCreateRetryMs - now));
            if (g_hudWnd && IsWindow(g_hudWnd)) SetTimer(g_hudWnd, TIMER_WV_CREATE_RETRY, rem, nullptr);
            return;
        }
    }

    uint64_t ep = ++g_wvEpoch;
    g_loadedRevision = -1;
    g_wvState = WvState::Creating;
    g_wvNativeSuspended = false;
    g_trySuspendInFlight = false;
    g_hudNavigating = true;
    g_hudPaused = false;
    g_hudCtrlVisible = false;
    g_hudPowerMode = "active";
    if (g_hudWnd && IsWindow(g_hudWnd)) {
        SetTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG, 10000, nullptr);
    }
    UpdateVrGate();
    SyncNativeTrayPollTimer();

    std::wstring wvData = g_payload.dataRoot + L"\\runtime\\wv2-profile";
    EnsureDir(wvData);
    auto* envH = new EnvHandler(ep);
    HRESULT hr = CreateSystemWebView2Environment(wvData.c_str(), envH);
    envH->Release();
    if (FAILED(hr)) {
        HandleWebViewCreateFailure(ep, hr);
    }
}

void HotWakeWebView() {
    ++g_suspendSeq;
    if (g_wvNativeSuspended && g_hudWv) {
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
            wv3->Resume();
            wv3->Release();
        }
    }
    g_wvNativeSuspended = false;
    if (g_hudWv) {
        ICoreWebView2_19* wv19 = nullptr;
        if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_19, reinterpret_cast<void**>(&wv19))) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_NORMAL);
            wv19->Release();
        }
    }
    g_wvState = WvState::Active;
    if (g_pendingWake.needReload) {
        g_pendingWake.needReload = false;
        g_loadedRevision = -1;
    }
}

void PerformNativeSuspend(uint64_t seq) {
    if (g_quitting || g_wvState != WvState::Suspending || seq != g_suspendSeq || HasWebViewDemand()) return;
    if (g_hudCtrl) {
        g_hudCtrl->put_IsVisible(FALSE);
        g_hudCtrlVisible = false;
    }
    if (!g_testMode && g_hudWnd && IsWindow(g_hudWnd)) {
        ShowWindow(g_hudWnd, SW_HIDE);
        g_hudWindowShown = false;
        g_hudVisibleStyle = false;
    }
    if (g_hudWv) {
        ICoreWebView2_19* wv19 = nullptr;
        if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_19, reinterpret_cast<void**>(&wv19))) && wv19) {
            wv19->put_MemoryUsageTargetLevel(COREWEBVIEW2_MEMORY_USAGE_TARGET_LEVEL_LOW);
            wv19->Release();
        }
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(g_hudWv->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
            g_trySuspendInFlight = true;
            auto* h = new TrySuspendHandler(g_wvEpoch, seq);
            HRESULT hr = wv3->TrySuspend(h);
            h->Release();
            wv3->Release();
            if (SUCCEEDED(hr)) return;
            g_trySuspendInFlight = false;
        }
    }
    // Soft-paused fallback (never revert to Active while frontend is paused!)
    g_wvState = WvState::Suspended;
    g_wvNativeSuspended = false;
    g_hudPowerMode = "release";
    if (g_hudWnd && IsWindow(g_hudWnd)) SetTimer(g_hudWnd, TIMER_IDLE_DESTROY, g_idleDestroyMs, nullptr);
    SyncNativeTrayPollTimer();
}

void BeginDestroyWebView() {
    if (g_quitting || g_wvState == WvState::Cold || g_wvState == WvState::Destroying) return;
    if (HasWebViewDemand()) { ApplyAll(); return; }

    CleanupRetiringWebView();
    if (g_hudWnd && IsWindow(g_hudWnd)) {
        KillTimer(g_hudWnd, TIMER_IDLE_SUSPEND); g_idleSuspendArmed = false;
        KillTimer(g_hudWnd, TIMER_IDLE_ACK);
        KillTimer(g_hudWnd, TIMER_IDLE_DESTROY);
        KillTimer(g_hudWnd, TIMER_HUD_RECOVERY);
        KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
    }

    g_wvState = WvState::Destroying;
    g_wvNativeSuspended = false;
    g_trySuspendInFlight = false;
    g_hudPaused = false;
    g_hudNavigating = false;
    g_loadedRevision = -1;
    g_hudWindowShown = false;
    g_hudVisibleStyle = false;
    g_hudPresentationApplied = false;
    g_hudCtrlVisible = false;
    g_hudLayerActive = false;
    g_wakeAfterDestroy = false;
    g_hudPowerMode = "cold";
    ClearMgrCreating(false);
    CancelAsyncCalls(false);
    UpdateVrGate();

    if (!g_testMode && g_hudWnd && IsWindow(g_hudWnd)) {
        SetLayeredWindowAttributes(g_hudWnd, 0, 0, LWA_ALPHA);
        g_hudOpacity = 0;
        SetWindowPos(g_hudWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        ShowWindow(g_hudWnd, SW_HIDE);
    }

    uint64_t ep = ++g_wvEpoch;
    g_retiringEpoch = ep;

    if (g_wvEnv) {
        ICoreWebView2Environment5* env5 = nullptr;
        if (SUCCEEDED(g_wvEnv->QueryInterface(IID_ICoreWebView2Environment5, reinterpret_cast<void**>(&env5))) && env5) {
            g_retiringEnv = env5;
            auto* eh = new BrowserProcessExitedHandler(ep);
            if (SUCCEEDED(g_retiringEnv->add_BrowserProcessExited(eh, &g_retiringExitToken))) {
                g_retiringHasToken = true;
            }
            eh->Release();
        }
    }
    DWORD bpid = g_wvBrowserPid;
    if (bpid == 0 && g_hudWv) {
        UINT32 pid32 = 0;
        if (SUCCEEDED(g_hudWv->get_BrowserProcessId(&pid32))) bpid = static_cast<DWORD>(pid32);
    }
    if (bpid != 0) {
        g_retiringBrowserProc = OpenProcess(SYNCHRONIZE, FALSE, bpid);
        if (g_retiringBrowserProc) {
            RegisterWaitForSingleObject(&g_retiringWaitObj, g_retiringBrowserProc, OnRetiringBrowserProcWait,
                                        reinterpret_cast<PVOID>(static_cast<uintptr_t>(ep)), INFINITE, WT_EXECUTEONLYONCE);
        }
    }

    if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
    if (g_mgrWv) { g_mgrWv->Release(); g_mgrWv = nullptr; }
    if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
    if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
    if (g_hudWv) { g_hudWv->Release(); g_hudWv = nullptr; }
    if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
    g_wvBrowserPid = 0;

    if (g_hudWnd && IsWindow(g_hudWnd)) {
        SetTimer(g_hudWnd, TIMER_WV_DESTROY_TIMEOUT, 5000, nullptr);
    }
    SyncNativeTrayPollTimer();
    if (!g_retiringHasToken && !g_retiringWaitObj) {
        PostUiTask([ep] { FinishDestroyWebView(ep); });
    }
}

void FinishDestroyWebView(uint64_t ep) {
    if (g_quitting || g_wvState != WvState::Destroying || ep != g_retiringEpoch) return;
    CleanupRetiringWebView();
    g_wvState = WvState::Cold;
    g_hudNavigating = false;
    g_hudPaused = false;
    g_hudPowerMode = "cold";
    bool needWake = g_wakeAfterDestroy || HasWebViewDemand();
    g_wakeAfterDestroy = false;
    UpdateVrGate();
    SyncNativeTrayPollTimer();
    if (needWake) {
        ApplyAll();
    }
}

void RecreateWebViewEnvironment() {
    if (g_quitting) return;
    CleanupRetiringWebView();
    if (g_hudWnd && IsWindow(g_hudWnd)) {
        KillTimer(g_hudWnd, TIMER_IDLE_SUSPEND); g_idleSuspendArmed = false;
        KillTimer(g_hudWnd, TIMER_IDLE_ACK);
        KillTimer(g_hudWnd, TIMER_IDLE_DESTROY);
        KillTimer(g_hudWnd, TIMER_WV_WAKE_WATCHDOG);
    }
    CancelAsyncCalls(false);
    ClearMgrCreating(false);
    if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
    if (g_mgrWv) { g_mgrWv->Release(); g_mgrWv = nullptr; }
    if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
    if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
    if (g_hudWv) { g_hudWv->Release(); g_hudWv = nullptr; }
    if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
    g_wvBrowserPid = 0;
    g_wvState = WvState::Cold;
    g_wvNativeSuspended = false;
    g_trySuspendInFlight = false;
    g_hudPaused = false;
    g_hudNavigating = false;
    g_hudCtrlVisible = false;
    g_loadedRevision = -1;
    if (HasWebViewDemand()) {
        StartWebViewCreation(false);
    } else {
        g_hudPowerMode = "cold";
        ApplyAll();
    }
}

// ============================================================================
// Offscreen CapturePreview Helper (shared_ptr lifetime-safe!)
// ============================================================================
struct CaptureSyncCtx {
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    ~CaptureSyncCtx() { if (ev) CloseHandle(ev); }
};

class CapturePreviewHandler : public ICoreWebView2CapturePreviewCompletedHandler {
    std::atomic<ULONG> ref_{1};
    IStream* stream_;
    std::wstring dstPath_;
    std::shared_ptr<CaptureSyncCtx> ctx_;
public:
    CapturePreviewHandler(IStream* s, std::wstring p, std::shared_ptr<CaptureSyncCtx> ctx)
        : stream_(s), dstPath_(std::move(p)), ctx_(std::move(ctx)) {
        if (stream_) stream_->AddRef();
    }
    ~CapturePreviewHandler() { if (stream_) stream_->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CapturePreviewCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CapturePreviewCompletedHandler*>(this); AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr) override {
        bool ok = false;
        if (SUCCEEDED(hr) && stream_) {
            STATSTG st{};
            LARGE_INTEGER zero{};
            if (SUCCEEDED(stream_->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0 && st.cbSize.QuadPart < 32 * 1024 * 1024) {
                stream_->Seek(zero, STREAM_SEEK_SET, nullptr);
                std::vector<uint8_t> buf(static_cast<size_t>(st.cbSize.QuadPart));
                ULONG got = 0;
                if (SUCCEEDED(stream_->Read(buf.data(), static_cast<ULONG>(buf.size()), &got)) && got == buf.size()) {
                    ok = WriteFileAtomic(dstPath_, buf.data(), buf.size(), false);
                }
            }
        }
        if (ctx_) {
            ctx_->ok = ok;
            SetEvent(ctx_->ev);
        }
        return S_OK;
    }
};

bool CaptureWebViewPngFromWorker(bool isManager, const std::wstring& outFile) {
    auto ctx = std::make_shared<CaptureSyncCtx>();
    PostUiTask([isManager, outFile, ctx] {
        ICoreWebView2* wv = isManager ? g_mgrWv : g_hudWv;
        if (!wv) { SetEvent(ctx->ev); return; }
        IStream* strm = nullptr;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &strm)) || !strm) { SetEvent(ctx->ev); return; }
        auto* h = new CapturePreviewHandler(strm, outFile, ctx);
        HRESULT hr = wv->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, strm, h);
        h->Release();
        strm->Release();
        if (FAILED(hr)) SetEvent(ctx->ev);
    });
    if (WaitForSingleObject(ctx->ev, 10000) != WAIT_OBJECT_0) return false;
    return ctx->ok;
}

// ============================================================================
// Bridge Process Lifecycle (Job Object + Ready Wait)
// ============================================================================
bool StartBridgeAndWait() {
    std::wstring bridgeExe = g_payload.appRoot + L"\\runtime\\SimRacingBridge.exe";
    if (!FileExists(bridgeExe)) return false;

    HANDLE oldBridge = nullptr;
    {
        WinGuard lk(g_bridgeMu);
        if (g_quitting) return false;
        if (!g_jobObject) {
            g_jobObject = CreateJobObjectW(nullptr, nullptr);
            if (g_jobObject) {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
                jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(g_jobObject, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
            }
        }
        oldBridge = g_bridgeProc;
        g_bridgeProc = nullptr;
        g_bridgePid = 0;
    }
    if (oldBridge) {
        if (WaitForSingleObject(oldBridge, 0) == WAIT_TIMEOUT) {
            TerminateProcess(oldBridge, 0);
            WaitForSingleObject(oldBridge, 500);
        }
        CloseHandle(oldBridge);
    }

    // If --test-mode provided an isolated USERPROFILE, pass custom environment block so Bridge reads isolated settings.json!
    std::vector<wchar_t> envBlock;
    LPVOID envPtr = nullptr;
    DWORD creationFlags = CREATE_NO_WINDOW;
    if (!g_overrideUserProfile.empty()) {
        LPWCH curEnv = GetEnvironmentStringsW();
        if (curEnv) {
            const wchar_t* p = curEnv;
            bool replaced = false;
            while (*p) {
                size_t len = wcslen(p);
                if (_wcsnicmp(p, L"USERPROFILE=", 12) == 0) {
                    std::wstring entry = L"USERPROFILE=" + g_overrideUserProfile;
                    envBlock.insert(envBlock.end(), entry.begin(), entry.end());
                    envBlock.push_back(L'\0');
                    replaced = true;
                } else {
                    envBlock.insert(envBlock.end(), p, p + len + 1);
                }
                p += len + 1;
            }
            if (!replaced) {
                std::wstring entry = L"USERPROFILE=" + g_overrideUserProfile;
                envBlock.insert(envBlock.end(), entry.begin(), entry.end());
                envBlock.push_back(L'\0');
            }
            envBlock.push_back(L'\0');
            FreeEnvironmentStringsW(curEnv);
            envPtr = envBlock.data();
            creationFlags |= CREATE_UNICODE_ENVIRONMENT;
        }
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + bridgeExe + L"\"";
    std::wstring workDir = g_payload.appRoot + L"\\runtime";

    if (!CreateProcessW(bridgeExe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        creationFlags, envPtr, workDir.c_str(), &si, &pi)) {
        ReportError("Failed to launch SimRacingBridge.exe, gle=" + std::to_string(GetLastError()));
        return false;
    }
    CloseHandle(pi.hThread);
    HANDLE waitProc = nullptr;
    {
        WinGuard lk(g_bridgeMu);
        if (g_quitting) {
            TerminateProcess(pi.hProcess, 0);
            CloseHandle(pi.hProcess);
            return false;
        }
        g_bridgeProc = pi.hProcess;
        g_bridgePid = pi.dwProcessId;
        if (g_jobObject) AssignProcessToJobObject(g_jobObject, g_bridgeProc);
        DuplicateHandle(GetCurrentProcess(), g_bridgeProc, GetCurrentProcess(), &waitProc, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0);
    }

    // Wait up to 20 seconds for Bridge HTTP /clock (covers Defender cold-scan of .NET binary)
    // Abort immediately if the Bridge process exits early.
    bool ready = false;
    double deadline = NowMonotonicMs() + 20000.0;
    while (NowMonotonicMs() < deadline) {
        if (g_quitting) break;
        if (waitProc && WaitForSingleObject(waitProc, 0) == WAIT_OBJECT_0) {
            DWORD ec = 0;
            GetExitCodeProcess(waitProc, &ec);
            ReportError("SimRacingBridge exited prematurely with code " + std::to_string(ec));
            break;
        }
        std::string body;
        if (HttpGetLocal(g_bridgePort, L"/clock", body, 400)) {
            ready = true;
            break;
        }
        Sleep(60);
    }
    if (waitProc) CloseHandle(waitProc);
    if (!ready) {
        ReportError("SimRacingBridge HTTP /clock did not become ready on port " + std::to_string(g_bridgePort));
    }
    return ready;
}

void StopBridge() {
    HANDLE proc = nullptr;
    HANDLE job = nullptr;
    {
        WinGuard lk(g_bridgeMu);
        proc = g_bridgeProc;
        g_bridgeProc = nullptr;
        g_bridgePid = 0;
        job = g_jobObject;
        g_jobObject = nullptr;
    }
    if (proc) {
        TerminateProcess(proc, 0);
        WaitForSingleObject(proc, 1500);
        CloseHandle(proc);
    }
    if (job) {
        CloseHandle(job);
    }
}

// ============================================================================
// File Watcher Thread (watches dataRoot/runtime & dataRoot/assets)
// ============================================================================
void StartFileWatcher() {
    g_watcherStop = false;
    g_watcherThread = StartWinThread([] {
        HANDLE hDir = CreateFileW(g_payload.dataRoot.c_str(), FILE_LIST_DIRECTORY,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (hDir == INVALID_HANDLE_VALUE) return;
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::vector<uint8_t> buf(16384);
        while (!g_watcherStop) {
            ResetEvent(ov.hEvent);
            DWORD bytes = 0;
            BOOL ok = ReadDirectoryChangesW(hDir, buf.data(), static_cast<DWORD>(buf.size()), TRUE,
                                            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                            &bytes, &ov, nullptr);
            if (!ok) { Sleep(500); continue; }
            while (!g_watcherStop) {
                DWORD w = WaitForSingleObject(ov.hEvent, 250);
                if (w == WAIT_OBJECT_0) break;
            }
            if (g_watcherStop) {
                if (CancelIo(hDir)) {
                    DWORD dummy = 0;
                    GetOverlappedResult(hDir, &ov, &dummy, TRUE);
                }
                break;
            }
            if (!GetOverlappedResult(hDir, &ov, &bytes, FALSE) || bytes == 0) continue;

            bool desktopChanged = false, layoutChanged = false;
            std::set<std::string> packsChanged;
            size_t off = 0;
            while (off < bytes) {
                auto* info = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buf.data() + off);
                std::wstring fn(info->FileName, info->FileNameLength / sizeof(wchar_t));
                std::wstring low = ToLowerWide(fn);
                if (low == L"runtime\\desktop.json") desktopChanged = true;
                else if (low == L"assets\\layout.json") layoutChanged = true;
                else if (low.rfind(L"assets\\wheel-packs\\", 0) == 0 && low.size() > 24 &&
                         low.compare(low.size() - 5, 5, L".json") == 0) {
                    std::string base = WideToUtf8(fn.substr(19, fn.size() - 24));
                    if (base != "local-index") packsChanged.insert(base);
                }
                if (info->NextEntryOffset == 0) break;
                off += info->NextEntryOffset;
            }
            if (desktopChanged) PostUiTask([] { ReadDesktopSettings(); });
            if (layoutChanged) PostUiTask([] { PublishLayoutChange(); });
            if (!packsChanged.empty()) {
                std::vector<std::string> ids(packsChanged.begin(), packsChanged.end());
                PostUiTask([ids = std::move(ids)] {
                    QueueWheelResourcesChanged(ids);
                });
            }
        }
        CloseHandle(ov.hEvent);
        CloseHandle(hDir);
    });
}

void StopFileWatcher() {
    g_watcherStop = true;
    if (g_watcherThread) {
        WaitForSingleObject(g_watcherThread, 2500);
        CloseHandle(g_watcherThread);
        g_watcherThread = nullptr;
    }
}

// ============================================================================
// Tray Context Menu (exact match to desktop-main.js + Startup item)
// ============================================================================
void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    auto scLbl = [](int idx, const std::string& title) -> std::wstring {
        auto st = g_hotkeys.singleStateJson(idx);
        std::string s = title;
        if (st.get("ok").asBool(false)) s += " (" + g_hotkeys.labelFor(idx) + ")";
        return Utf8ToWide(s);
    };
    Json upd = g_updateService.snapshot();
    bool hasUpd = upd.get("verified").asBool(false) && upd.get("available").asBool(false);

    AppendMenuW(menu, MF_STRING, ID_TRAY_OVERVIEW, L"打开管理窗口");
    AppendMenuW(menu, MF_STRING, ID_TRAY_LAYOUT, scLbl(0, "编辑布局").c_str());
    AppendMenuW(menu, MF_STRING, ID_TRAY_INPUTS, L"方向盘");
    AppendMenuW(menu, MF_STRING, ID_TRAY_DEVICES, L"设备输入");
    AppendMenuW(menu, MF_STRING, ID_TRAY_UPDATES, hasUpd ? L"版本与更新 · 有可用更新" : L"版本与更新");
    AppendMenuW(menu, MF_STRING, ID_TRAY_VISIBILITY, scLbl(1, "显示 / 隐藏桌面 HUD").c_str());
    AppendMenuW(menu, MF_STRING, ID_TRAY_RESET_GPEAK, scLbl(2, "重置本段 G 峰值").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0), ID_TRAY_STARTUP, L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出叠加程序");

    HWND menuOwner = (g_trayOwnerWnd && IsWindow(g_trayOwnerWnd)) ? g_trayOwnerWnd : hwnd;
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(menuOwner);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, menuOwner, nullptr);
    PostMessageW(menuOwner, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case ID_TRAY_OVERVIEW: OpenManager("overview", true); break;
        case ID_TRAY_LAYOUT: OpenManager("layout", true); break;
        case ID_TRAY_INPUTS: OpenManager("inputs", true); break;
        case ID_TRAY_DEVICES: OpenManager("devices", true); break;
        case ID_TRAY_UPDATES: OpenManager("updates", true); break;
        case ID_TRAY_VISIBILITY: ToggleOverlayVisibility(); break;
        case ID_TRAY_RESET_GPEAK: ResetGPeak(); break;
        case ID_TRAY_STARTUP: SetStartupEnabled(!IsStartupEnabled()); break;
        case ID_TRAY_EXIT: CloseManager(true); break;
        default: break;
    }
}

// ============================================================================
// Window Procedures (HUD + Frameless Manager)
// ============================================================================
LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_wmTaskbarCreated && g_wmTaskbarCreated != 0) {
        g_tray.recreateIcon();
        return 0;
    }
    switch (msg) {
        case WM_POST_TASK:
            DrainUiTasks();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_TRAYICON:
            if (lp == WM_LBUTTONUP) OpenManager("overview", true);
            else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) ShowTrayMenu(hwnd);
            return 0;
        case WM_SHOW_MGR:
            OpenManager(lp == 1 ? "layout" : "overview", wp != 0);
            return 0;
        case WM_HOTKEY: {
            if (g_quitting || g_closeBusy || g_closingManager) return 0;
            int act = g_hotkeys.matchHotkeyId(static_cast<int>(wp));
            if (act == 0) LayoutShortcutAction();
            else if (act == 1) ToggleOverlayVisibility();
            else if (act == 2) ResetGPeak();
            return 0;
        }
        case WM_TIMER:
            if (wp == TIMER_TRAY_WATCHDOG) {
                g_tray.tickWatchdog();
            } else if (wp == TIMER_AUTO_DISPLAY) {
                if (!g_quitting && !g_testMode && g_desktopSettings.get("monitor").asInt(0) == 0 && !IsMgrAlive()) {
                    auto ds = EnumerateDisplays();
                    auto d = SelectedDisplay(ds);
                    if (d.id != g_autoDisplayId) { g_autoDisplayId = d.id; ApplyAll(); }
                }
            } else if (wp == TIMER_HUD_RECOVERY) {
                KillTimer(hwnd, TIMER_HUD_RECOVERY);
                if (!g_quitting && !IsMgrAlive()) {
                    g_loadedRevision = -1;
                    ApplyAll();
                }
            } else if (wp == TIMER_UPDATE_INITIAL) {
                KillTimer(hwnd, TIMER_UPDATE_INITIAL);
                if (!g_testMode) SpawnDetachedThread([] { g_updateService.check(false); });
            } else if (wp == TIMER_UPDATE_PERIODIC) {
                if (!g_testMode) SpawnDetachedThread([] { g_updateService.check(false); });
            } else if (wp == TIMER_ASYNC_GC) {
                GcExpiredAsyncCalls();
            } else if (wp == TIMER_WHEEL_DEBOUNCE) {
                FlushPendingWheelResources();
            } else if (wp == TIMER_IDLE_SUSPEND) {
                KillTimer(hwnd, TIMER_IDLE_SUSPEND);
                g_idleSuspendArmed = false;
                if (!g_quitting && !HasWebViewDemand() && g_wvState == WvState::Active && !g_hudNavigating && g_hudWv) {
                    uint64_t seq = ++g_suspendSeq;
                    g_wvState = WvState::Suspending;
                    g_hudPaused = true;
                    g_hudPowerMode = "release";
                    UpdateVrGate();
                    Json p = Json::object();
                    p["mode"] = "release";
                    p["seq"] = static_cast<int64_t>(seq);
                    SendWebEvent(g_hudWv, "power-state", p);
                    SetTimer(hwnd, TIMER_IDLE_ACK, 1500, nullptr);
                    SyncNativeTrayPollTimer();
                }
            } else if (wp == TIMER_IDLE_ACK) {
                KillTimer(hwnd, TIMER_IDLE_ACK);
                if (!g_quitting && g_wvState == WvState::Suspending && !g_trySuspendInFlight && !HasWebViewDemand()) {
                    PerformNativeSuspend(g_suspendSeq);
                }
            } else if (wp == TIMER_IDLE_DESTROY) {
                KillTimer(hwnd, TIMER_IDLE_DESTROY);
                if (!g_quitting && g_wvState == WvState::Suspended && !HasWebViewDemand()) {
                    BeginDestroyWebView();
                }
            } else if (wp == TIMER_WV_DESTROY_TIMEOUT) {
                KillTimer(hwnd, TIMER_WV_DESTROY_TIMEOUT);
                if (!g_quitting && g_wvState == WvState::Destroying) {
                    FinishDestroyWebView(g_retiringEpoch);
                }
            } else if (wp == TIMER_WV_WAKE_WATCHDOG) {
                KillTimer(hwnd, TIMER_WV_WAKE_WATCHDOG);
                if (!g_quitting && g_wvState == WvState::Creating && !g_hudWv) {
                    HandleWebViewCreateFailure(g_wvEpoch, E_FAIL);
                }
            } else if (wp == TIMER_WV_CREATE_RETRY) {
                KillTimer(hwnd, TIMER_WV_CREATE_RETRY);
                if (!g_quitting && g_wvState == WvState::Cold && HasWebViewDemand()) {
                    StartWebViewCreation(false);
                }
            } else if (wp == TIMER_MGR_CREATE_TIMEOUT) {
                ClearMgrCreating(true);
            } else if (wp == TIMER_IDLE_TRAY_POLL) {
                TrayPollTick();
            } else if (wp == TIMER_BRIDGE_WATCH) {
                if (!g_quitting && !g_bridgeRestarting.load()) {
                    bool needRestart = false;
                    DWORD ec = 0;
                    bool hadProc = false;
                    {
                        WinGuard lk(g_bridgeMu);
                        if (!g_bridgeProc) {
                            needRestart = true;
                        } else if (WaitForSingleObject(g_bridgeProc, 0) == WAIT_OBJECT_0) {
                            hadProc = true;
                            GetExitCodeProcess(g_bridgeProc, &ec);
                            needRestart = true;
                        }
                    }
                    if (needRestart) {
                        double now = NowMonotonicMs();
                        if (now >= g_nextBridgeRestartAt) {
                            if (hadProc) {
                                ReportError("SimRacingBridge exited unexpectedly (code=" + std::to_string(ec) + "), restarting...");
                            } else {
                                ReportError("SimRacingBridge is not running, retrying startup...");
                            }
                            g_bridgeRestarting = true;
                            int attempt = std::min(g_bridgeRestartAttempts++, 5);
                            double backoffMs = std::min(15000.0, 1000.0 * (1 << attempt));
                            g_nextBridgeRestartAt = now + backoffMs;
                            if (!SpawnDetachedThread([] {
                                    bool ok = StartBridgeAndWait();
                                    PostUiTask([ok] {
                                        g_bridgeRestarting = false;
                                        if (ok) {
                                            g_bridgeRestartAttempts = 0;
                                            g_loadedRevision = -1;
                                            ApplyAll();
                                        }
                                    });
                                })) {
                                g_bridgeRestarting = false;
                            }
                        }
                    }
                }
            }
            return 0;
        case WM_DPICHANGED:
            g_tray.recreateIcon();
            ApplyAll();
            return 0;
        case WM_DISPLAYCHANGE:
            ApplyAll();
            return 0;
        case WM_SIZE:
            if (g_hudCtrl) {
                RECT rc{}; GetClientRect(hwnd, &rc);
                g_hudCtrl->put_Bounds(rc);
            }
            return 0;
        case WM_SHOWWINDOW:
            if (wp != FALSE && HudMessagingReady()) {
                SendWebEvent(g_hudWv, "ui-draw-demand", Json(true));
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_SETFOCUS:
            if (g_hudCtrl) g_hudCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && g_referenceInteracting) {
                g_referenceInteracting = false;
                if (g_hudWv) {
                    Json p = Json::object(); p["reason"] = "现场编辑已失去焦点";
                    SendWebEvent(g_hudWv, "scene-input-cancelled", p);
                }
                PublishAll();
            } else if (LOWORD(wp) != WA_INACTIVE && g_sceneInputCaptured && g_hudCtrl) {
                g_hudCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CLOSE:
            if (!g_quitting) { CloseManager(true); return 0; }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_EXIT_APP:
            g_quitting = true;
            if (g_quittingEv) SetEvent(g_quittingEv);
            KillTimer(hwnd, TIMER_IDLE_SUSPEND); g_idleSuspendArmed = false;
            KillTimer(hwnd, TIMER_IDLE_ACK);
            KillTimer(hwnd, TIMER_IDLE_DESTROY);
            KillTimer(hwnd, TIMER_WV_DESTROY_TIMEOUT);
            KillTimer(hwnd, TIMER_WV_WAKE_WATCHDOG);
            KillTimer(hwnd, TIMER_WV_CREATE_RETRY);
            KillTimer(hwnd, TIMER_MGR_CREATE_TIMEOUT);
            KillTimer(hwnd, TIMER_IDLE_TRAY_POLL); g_idleTrayPollArmed = false;
            ClearMgrCreating(false);
            CleanupRetiringWebView();
            CancelAsyncCalls(false);
            DisposeHudLayerHooks();
            g_hotkeys.unregisterAll();
            g_tray.dispose();
            g_updateService.dispose();
            g_vrManager.dispose();
            g_fh6Manager.dispose();
            StopFileWatcher();
            g_ipcServer.stop();
            if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
            if (g_mgrWv) { g_mgrWv->Release(); g_mgrWv = nullptr; }
            if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
            if (g_hudWv) { g_hudWv->Release(); g_hudWv = nullptr; }
            if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
            if (IsMgrAlive()) DestroyWindow(g_mgrWnd);
            if (g_trayOwnerWnd && IsWindow(g_trayOwnerWnd)) { DestroyWindow(g_trayOwnerWnd); g_trayOwnerWnd = nullptr; }
            StopBridge();
            DestroyWindow(hwnd);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK MgrWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp == TRUE) {
                if (IsZoomed(hwnd)) {
                    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{sizeof(mi)};
                    if (GetMonitorInfoW(mon, &mi)) params->rgrc[0] = mi.rcWork;
                }
                return 0;
            }
            break;
        case WM_APP_START_DRAG:
            if (!g_testMode && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            }
            return 0;
        case WM_APP_START_RESIZE: {
            int dir = static_cast<int>(wp);
            if (!g_testMode && g_mgrResizable && !IsZoomed(hwnd) &&
                dir >= 1 && dir <= 8 && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
                ReleaseCapture();
                SendMessageW(hwnd, WM_SYSCOMMAND, static_cast<WPARAM>(SC_SIZE | dir), 0);
            }
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            UINT dpi = GetDpiForWindow(hwnd);
            double scale = dpi ? (static_cast<double>(dpi) / 96.0) : 1.0;
            int minW = g_directSaved.valid ? 600 : 960;
            int minH = g_directSaved.valid ? 480 : 640;
            mmi->ptMinTrackSize.x = static_cast<LONG>(std::lround(minW * scale));
            mmi->ptMinTrackSize.y = static_cast<LONG>(std::lround(minH * scale));
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
                LONG monW = mi.rcMonitor.right - mi.rcMonitor.left;
                LONG monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
                mmi->ptMaxTrackSize.x = std::max<LONG>(mmi->ptMaxTrackSize.x, std::max<LONG>(mmi->ptMaxSize.x, monW));
                mmi->ptMaxTrackSize.y = std::max<LONG>(mmi->ptMaxTrackSize.y, std::max<LONG>(mmi->ptMaxSize.y, monH));
            }
            return 0;
        }
        case WM_NCHITTEST: {
            if (!IsZoomed(hwnd) && g_mgrResizable) {
                POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
                RECT rc{}; GetWindowRect(hwnd, &rc);
                constexpr int kBorder = 6;
                bool l = pt.x < rc.left + kBorder;
                bool r = pt.x >= rc.right - kBorder;
                bool t = pt.y < rc.top + kBorder;
                bool b = pt.y >= rc.bottom - kBorder;
                if (t && l) return HTTOPLEFT;
                if (t && r) return HTTOPRIGHT;
                if (b && l) return HTBOTTOMLEFT;
                if (b && r) return HTBOTTOMRIGHT;
                if (l) return HTLEFT;
                if (r) return HTRIGHT;
                if (t) return HTTOP;
                if (b) return HTBOTTOM;
            }
            return HTCLIENT;
        }
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_MINIMIZE && !g_closeBusy && !g_closingManager) {
                MinimizeManager();
                return 0;
            }
            if ((wp & 0xFFF0) == SC_MAXIMIZE && !g_mgrMaximizable) return 0;
            break;
        case WM_DPICHANGED: {
            if (lp && !IsZoomed(hwnd)) {
                const RECT* suggested = reinterpret_cast<const RECT*>(lp);
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            if (g_mgrCtrl) {
                RECT rc{}; GetClientRect(hwnd, &rc);
                g_mgrCtrl->put_Bounds(rc);
            }
            return 0;
        }
        case WM_SIZE:
            if (g_mgrCtrl) {
                RECT rc{}; GetClientRect(hwnd, &rc);
                g_mgrCtrl->put_Bounds(rc);
            }
            if (wp == SIZE_MINIMIZED) {
                g_mgrWasMinimized = true;
                g_reference.paused = true;
                StopShortcutRecordingAndSync(false);
                if (!g_minimizingManager) {
                    if (g_mgrWv) SendWebEvent(g_mgrWv, "manager-suspended", Json(true));
                    if (!g_directChanging) ApplyAll();
                    if (!g_closingManager && !g_closeBusy) {
                        MinimizeManager();
                    }
                }
                return 0;
            }
            if ((wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) && (g_mgrWasMinimized || g_reference.paused)) {
                g_mgrWasMinimized = false;
                g_reference.paused = false;
                if (!g_directSaved.valid && !g_directEditor.active) {
                    g_mgrResizable = true;
                    g_mgrMaximizable = true;
                }
                if (g_mgrWv) SendWebEvent(g_mgrWv, "manager-suspended", Json(false));
                if (!g_directChanging) {
                    ApplyAll();
                }
                return 0;
            }
            if (!g_directChanging) {
                auto ds = EnumerateDisplays();
                auto d = SelectedDisplay(ds);
                CommitHudShape(d);
                PublishAll();
            }
            return 0;
        case WM_SHOWWINDOW:
            if (!g_directChanging && !g_closingManager && !g_quitting) {
                if (wp != FALSE && g_mgrWasMinimized && !IsIconic(hwnd)) {
                    g_mgrWasMinimized = false;
                    g_reference.paused = false;
                    if (g_mgrWv) SendWebEvent(g_mgrWv, "manager-suspended", Json(false));
                }
                PostUiTask([] {
                    if (!g_directChanging && !g_quitting) ApplyAll();
                });
            }
            break;
        case WM_MOVE:
            if (!g_directChanging) {
                auto ds = EnumerateDisplays();
                auto d = SelectedDisplay(ds);
                CommitHudShape(d);
                PublishAll();
            }
            return 0;
        case WM_SETFOCUS:
            if (g_mgrCtrl) g_mgrCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) != WA_INACTIVE) {
                if (g_restoreMgrMaximized) {
                    g_restoreMgrMaximized = false;
                    ShowWindow(hwnd, SW_MAXIMIZE);
                }
                if (g_mgrCtrl) g_mgrCtrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            } else {
                StopShortcutRecordingAndSync(true);
            }
            break;
        case WM_CLOSE:
            if (!g_closingManager && !g_quitting) { CloseManager(false); return 0; }
            break;
        case WM_DESTROY:
            g_closeBusy = false;
            g_minimizingManager = false;
            g_mgrWasMinimized = false;
            CancelAsyncCalls(true);
            StopShortcutRecordingAndSync(false);
            g_referenceSuppressed = false;
            g_restoreMgrMaximized = false;
            g_referenceInteracting = false;
            g_directSaved = SavedMgrState{};
            g_directEditor = DirectEditorState{};
            g_directLayoutKey.clear();
            g_lastManagerState.clear();
            g_sceneDragging = false;
            g_referenceGestureActive = false;
            g_reference = {false, false, "ghost"};
            g_managerDisplayId = 0;
            if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
            if (g_mgrWv) { g_mgrWv->Release(); g_mgrWv = nullptr; }
            g_mgrWnd = nullptr;
            ClearMgrCreating(false);
            if (!g_quitting && !g_quitAfterManager) {
                if (g_hudWv && !g_hudNavigating) ExecJs(g_hudWv, "window.OverlayUIHost?.managerClosed?.()");
                ApplyAll();
            }
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================================
// Command-line parsing & Test Diagnostics
// ============================================================================
void ParseCommandLine(bool& trayOnly, bool& noActivate, std::wstring& testDiagFile) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--tray") trayOnly = true;
        else if (a == L"--open-layout") g_openLayout = true;
        else if (a == L"--open-without-activation") noActivate = true;
        else if (a == L"--test-mode") g_testMode = true;
        else if (a == L"--port" && i + 1 < argc) g_overridePort = _wtoi(argv[++i]);
        else if (a == L"--app-dir" && i + 1 < argc) g_overrideAppDir = argv[++i];
        else if (a == L"--data-dir" && i + 1 < argc) g_overrideDataDir = argv[++i];
        else if (a == L"--user-profile" && i + 1 < argc) g_overrideUserProfile = argv[++i];
        else if (a == L"--test-info" && i + 1 < argc) testDiagFile = argv[++i];
        else if (a == L"--idle-suspend-ms" && i + 1 < argc) {
            int v = _wtoi(argv[++i]);
            if (v >= 200) g_idleSuspendMs = static_cast<UINT>(v);
            g_testAllowAutoIdle = true;
        } else if (a == L"--idle-destroy-ms" && i + 1 < argc) {
            int v = _wtoi(argv[++i]);
            if (v >= 500) g_idleDestroyMs = static_cast<UINT>(v);
            g_testAllowAutoIdle = true;
        }
    }
    LocalFree(argv);
}

Json HandleTestDiag(const std::string& query) {
    auto getParam = [&](const std::string& key) -> std::string {
        std::string needle = key + "=";
        size_t pos = query.find(needle);
        if (pos == std::string::npos) return {};
        size_t end = query.find('&', pos + needle.size());
        std::string raw = query.substr(pos + needle.size(), end == std::string::npos ? std::string::npos : end - (pos + needle.size()));
        // Simple %XX decode
        std::string out;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '%' && i + 2 < raw.size()) {
                char hex[3] = {raw[i + 1], raw[i + 2], 0};
                out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
                i += 2;
            } else if (raw[i] == '+') {
                out.push_back(' ');
            } else {
                out.push_back(raw[i]);
            }
        }
        return out;
    };

    std::string action = getParam("action");
    Json out = Json::object();
    if (action == "status") {
        struct StatusCtx {
            HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            Json data = Json::object();
            ~StatusCtx() { if (ev) CloseHandle(ev); }
        };
        auto ctx = std::make_shared<StatusCtx>();
        PostUiTask([ctx] {
            ctx->data = BuildStatusJson();
            ctx->data["hudNavigating"] = g_hudNavigating;
            ctx->data["managerReady"] = (g_mgrWv != nullptr);
            ctx->data["bridgePort"] = g_bridgePort;
            ctx->data["version"] = g_payload.version;
            ctx->data["wvState"] = WvStateName(g_wvState);
            ctx->data["wvEpoch"] = static_cast<int64_t>(g_wvEpoch);
            ctx->data["wvNativeSuspended"] = g_wvNativeSuspended;
            ctx->data["hudPaused"] = g_hudPaused;
            ctx->data["browserPid"] = static_cast<int64_t>(g_wvBrowserPid);
            ctx->data["vrConsumerActive"] = g_vrManager.isConsumerActive();
            ctx->data["trayStatus"] = g_tray.getStatus();
            ctx->data["hudPowerMode"] = g_hudPowerMode;
            SetEvent(ctx->ev);
        });
        if (WaitForSingleObject(ctx->ev, 5000) == WAIT_OBJECT_0) {
            out = std::move(ctx->data);
        } else {
            out["ok"] = false;
            out["error"] = "status timeout";
        }
    } else if (action == "set-visible") {
        bool vis = (getParam("visible") == "1" || getParam("visible") == "true");
        PostUiTask([vis] {
            Json next = g_desktopSettings;
            next["visible"] = vis;
            if (StoreDesktopSettings(next)) {
                if (vis && g_wvState == WvState::Cold) ResetWvCreateBackoff();
                ApplyAll();
            }
        });
        out["ok"] = true;
    } else if (action == "reset-gpeak") {
        PostUiTask([] { ResetGPeak(); });
        out["ok"] = true;
    } else if (action == "configure-vr") {
        std::string mode = getParam("mode");
        if (mode != "off" && mode != "openxr" && mode != "steamvr") {
            out["ok"] = false;
            out["error"] = "invalid vr mode";
        } else {
            PostUiTask([mode] {
                Json vr = VrManager::NormalizeVr(g_desktopSettings.get("vr"));
                vr["mode"] = mode;
                Json ds = g_desktopSettings;
                ds["vr"] = vr;
                if (StoreDesktopSettings(ds)) {
                    g_vrManager.configure(vr);
                    ApplyAll();
                }
            });
            out["ok"] = true;
        }
    } else if (action == "open-manager") {
        std::string page = getParam("page");
        if (page.empty()) page = "overview";
        PostUiTask([page] { OpenManager(page, false); });
        out["ok"] = true;
    } else if (action == "eval-hud" || action == "eval-mgr") {
        std::string js = getParam("js");
        std::string res;
        bool ok = ExecJsOnUiAndWait(action == "eval-mgr" ? &g_mgrWv : &g_hudWv, js, res, 8000);
        out["ok"] = ok;
        out["result"] = res;
    } else if (action == "eval-async-mgr" || action == "eval-async-hud") {
        std::string js = getParam("js");
        Json val;
        bool isMgr = (action == "eval-async-mgr");
        bool ok = CallJsAsyncOnUiAndWait(isMgr, isMgr ? &g_mgrWv : &g_hudWv, js, val, 8000);
        out["ok"] = ok;
        out["result"] = std::move(val);
    } else if (action == "capture-hud" || action == "capture-mgr") {
        std::string file = getParam("file");
        bool ok = CaptureWebViewPngFromWorker(action == "capture-mgr", Utf8ToWide(file));
        out["ok"] = ok;
    } else if (action == "quit") {
        PostUiTask([] { PostMessageW(g_hudWnd, WM_EXIT_APP, 0, 0); });
        out["ok"] = true;
    } else {
        out["ok"] = false;
        out["error"] = "unknown test action";
    }
    return out;
}

// Native zero-cmd.exe atomic self-replacement mode for portable single-file updates
int RunSelfReplaceMode(DWORD parentPid, const std::wstring& targetExe, const std::wstring& receiptPathArg) {
    auto writeFailureReceipt = [&](const std::string& reason) {
        std::wstring rPath = receiptPathArg;
        if (rPath.empty()) {
            std::wstring dataRoot = GetSharedProfileDir();
            if (!dataRoot.empty()) rPath = dataRoot + L"\\runtime\\updates\\install-state.json";
        }
        if (rPath.empty()) return;
        Json rec = Json::object();
        std::string prevText;
        if (ReadFileText(rPath, prevText, 64 * 1024)) {
            Json parsed;
            if (JsonParser::parse(prevText, parsed) && parsed.isObject()) rec = std::move(parsed);
        }
        rec["schema"] = 1;
        rec["phase"] = "error";
        rec["message"] = reason;
        rec["updatedAt"] = WideToUtf8(FormatIsoUtcNow());
        WriteTextAtomic(rPath, rec.dump(2) + "\n", false);
    };
    auto launchExe = [](const std::wstring& exePath) {
        STARTUPINFOW si{}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + exePath + L"\"";
        if (CreateProcessW(exePath.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    };

    if (targetExe.size() < 5 || !FileExists(targetExe)) {
        writeFailureReceipt("找不到原程序文件，无法完成更新替换。");
        return 2;
    }
    std::wstring low = ToLowerWide(targetExe);
    if (low.compare(low.size() - 4, 4, L".exe") != 0) {
        writeFailureReceipt("目标程序路径无效，无法完成更新替换。");
        return 2;
    }
    if (parentPid != 0) {
        HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
        if (hParent) {
            WaitForSingleObject(hParent, 20000);
            CloseHandle(hParent);
        }
    }
    std::wstring selfExe = GetSelfExePath();
    if (selfExe.empty() || _wcsicmp(selfExe.c_str(), targetExe.c_str()) == 0) {
        writeFailureReceipt("更新程序与目标文件路径冲突。");
        return 3;
    }
    std::wstring staged = targetExe + L".new." + std::to_wstring(GetCurrentProcessId());
    bool replaced = false;
    DWORD lastErr = 0;
    for (int i = 0; i < 24; ++i) {
        if (CopyFileW(selfExe.c_str(), staged.c_str(), FALSE) &&
            MoveFileExW(staged.c_str(), targetExe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            replaced = true;
            break;
        }
        lastErr = GetLastError();
        DeleteFileW(staged.c_str());
        Sleep(250);
    }
    if (!replaced) {
        std::string reason = (lastErr == ERROR_ACCESS_DENIED)
            ? "无法替换原程序文件：目录权限不足（如 Program Files），请将单文件移至可写目录后再更新。"
            : (lastErr == ERROR_SHARING_VIOLATION)
                ? "无法替换原程序文件：文件正被杀软或其他进程占用，请稍后重试。"
                : ("无法替换原程序文件（Windows 错误码 " + std::to_string(lastErr) + "），请手动替换或重试。");
        writeFailureReceipt(reason);
        launchExe(targetExe);  // Re-launch previous version so user immediately sees the error state
        return 4;
    }
    std::wstring dataRoot = GetSharedProfileDir();
    if (!dataRoot.empty()) {
        std::wstring activeModules = dataRoot + L"\\assets\\modules\\active.json";
        DeleteFileW(activeModules.c_str());
    }
    launchExe(targetExe);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // Fast-path headless helper modes (no single-instance lock, no WebView2!)
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            if (argc >= 3 && wcscmp(argv[1], L"--vr-host") == 0) {
                std::string mode = WideToUtf8(argv[2]);
                LocalFree(argv);
                return RunVrHostMode(mode.c_str());
            }
            if (argc >= 4 && wcscmp(argv[1], L"--self-replace") == 0) {
                DWORD ppid = static_cast<DWORD>(_wtoi(argv[2]));
                std::wstring target = argv[3];
                std::wstring receiptPath;
                for (int i = 4; i + 1 < argc; ++i) {
                    if (wcscmp(argv[i], L"--receipt") == 0) {
                        receiptPath = argv[i + 1];
                        break;
                    }
                }
                LocalFree(argv);
                return RunSelfReplaceMode(ppid, target, receiptPath);
            }
            LocalFree(argv);
        }
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_uiThreadId = GetCurrentThreadId();
    g_navDoneEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_quittingEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    std::wstring testInfoFile;
    ParseCommandLine(g_trayOnly, g_noActivate, testInfoFile);

    std::wstring mutexName = g_testMode
        ? (L"Local\\Lixing.SimRacingOverlay.Test." + std::to_wstring(GetCurrentProcessId()))
        : std::wstring(kMutexName);
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (!g_testMode && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kHudClass, nullptr);
        if (existing && (!g_trayOnly || g_openLayout)) {
            PostMessageW(existing, WM_SHOW_MGR, g_noActivate ? 0 : 1, g_openLayout ? 1 : 0);
        }
        if (hMutex) CloseHandle(hMutex);
        if (g_navDoneEv) CloseHandle(g_navDoneEv);
        if (g_quittingEv) CloseHandle(g_quittingEv);
        CoUninitialize();
        return 0;
    }

    g_hInst = hInst;
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_controlSession = RandomHex(16);
    g_ipcHudToken = RandomHex(32);
    g_ipcMgrToken = RandomHex(32);

    // 1. Extract embedded LZMA1 payload & prepare shared profile defaults
    g_payload = ExtractAndPreparePayload(hInst, kResPayload, g_overrideAppDir, g_overrideDataDir);
    if (!g_payload.ok) {
        ReportError("Payload extraction failed: " + g_payload.error);
        if (!g_testMode) {
            MessageBoxW(nullptr, Utf8ToWide("SimRacingOverlay 启动失败：" + g_payload.error).c_str(),
                        L"SimRacingOverlay", MB_OK | MB_ICONERROR);
        }
        if (hMutex) CloseHandle(hMutex);
        if (g_navDoneEv) CloseHandle(g_navDoneEv);
        if (g_quittingEv) CloseHandle(g_quittingEv);
        CoUninitialize();
        return 1;
    }

    // 2. Determine Bridge HTTP port from shared settings.json (or test override)
    if (g_overridePort > 0) {
        g_bridgePort = g_overridePort;
    } else {
        std::string cfgText;
        if (ReadFileText(g_payload.dataRoot + L"\\settings.json", cfgText, 256 * 1024)) {
            Json cfg;
            if (JsonParser::parse(cfgText, cfg)) {
                int p = cfg.get("httpPort").asInt(18764);
                if (p >= 1024 && p <= 65534) g_bridgePort = p;
            }
        }
    }
    g_baseUrl = "http://127.0.0.1:" + std::to_string(g_bridgePort) + "/";
    g_managerUrl = g_baseUrl + "manager.html";

    // 3. Start local loopback IPC server (sync layout save + manager /ipc + zero-base64 VR frames + test diag)
    g_ipcServer.start(
        g_bridgePort, g_ipcHudToken, g_ipcMgrToken, g_testMode,
        [](const Json& layout) {
            struct LayoutSaveCtx {
                HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                Json input;
                Json res = Json::object();
                ~LayoutSaveCtx() { if (ev) CloseHandle(ev); }
            };
            auto ctx = std::make_shared<LayoutSaveCtx>();
            ctx->input = layout;
            PostUiTask([ctx] {
                ctx->res = WriteLayoutFromRenderer(ctx->input);
                SetEvent(ctx->ev);
            });
            HANDLE waits[2] = {g_quittingEv, ctx->ev};
            if (WaitForMultipleObjects(2, waits, FALSE, 5000) != WAIT_OBJECT_0 + 1) {
                Json r = Json::object(); r["ok"] = false; r["error"] = "保存布局超时"; return r;
            }
            return ctx->res;
        },
        [](int epoch, const uint8_t* pixels, size_t len) {
            if (g_vrGateBlocked.load(std::memory_order_acquire)) return false;
            return g_vrManager.submitFrame(epoch, pixels, len);
        },
        [](const Json& req) {
            if (req.get("oneWay").asBool(false)) {
                PostUiTask([req] { HandleWebMessage(true, req, nullptr); });
                return Json::object();
            }
            struct IpcReplyCtx {
                HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                std::atomic<bool> done{false};
                Json out = Json::object();
                ~IpcReplyCtx() { if (ev) CloseHandle(ev); }
            };
            auto ctx = std::make_shared<IpcReplyCtx>();
            std::string op = req.get("op").asStr();
            // Do not kill interactive file dialogs or active slow downloads with arbitrary 240s wall-clock timeouts;
            // they exit cleanly on user completion, idle network stall, or g_quittingEv.
            DWORD timeoutMs = (op == "updates-download" || op == "wheel-download" || op == "updates-import")
                ? INFINITE
                : 30000;
            PostUiTask([req, ctx] {
                HandleWebMessage(true, req, [ctx](const Json& data) {
                    if (!ctx->done.exchange(true)) {
                        ctx->out["data"] = data;
                        SetEvent(ctx->ev);
                    }
                });
            });
            HANDLE waits[2] = {g_quittingEv, ctx->ev};
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);
            if (w != WAIT_OBJECT_0 + 1) {
                Json r = Json::object();
                r["rejected"] = true;
                r["error"] = (w == WAIT_OBJECT_0) ? "应用正在退出" : "桌面指令超时";
                return r;
            }
            return ctx->out;
        },
        g_testMode ? HandleTestDiag : LocalIpcServer::TestDiagFn{});

    // Create shared Job Object early so both SimRacingBridge and --vr-host are cleanly terminated on unexpected exit
    g_jobObject = CreateJobObjectW(nullptr, nullptr);
    if (g_jobObject) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(g_jobObject, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }

    // Record current native executable path for OBS Lua and SimHub plugin discovery
    if (!g_testMode) {
        std::wstring selfExe = GetSelfExePath();
        if (!selfExe.empty()) {
            WriteTextAtomic(g_payload.dataRoot + L"\\runtime\\native-host.path", WideToUtf8(selfExe) + "\n", false);
        }
    }

    // 4. Initialize backend services & read desktop settings
    g_wheelStore.init(g_payload.appRoot, g_payload.dataRoot);
    g_compHost.init(g_payload.dataRoot);
    g_vrManager.init(g_payload.appRoot, [] {
        PostUiTask([] { ApplyAll(); });
    }, g_jobObject, g_testMode);
    g_fh6Manager.init(
        g_payload.appRoot, g_payload.dataRoot, g_bridgePort,
        [](const std::string& key, const Json& val) {
            if (GetCurrentThreadId() == g_uiThreadId) {
                Json next = g_desktopSettings;
                next[key] = val;
                return StoreDesktopSettings(next);
            }
            struct SaveCtx {
                HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                std::string k;
                Json v;
                bool ok = false;
                ~SaveCtx() { if (ev) CloseHandle(ev); }
            };
            auto ctx = std::make_shared<SaveCtx>();
            ctx->k = key;
            ctx->v = val;
            PostUiTask([ctx] {
                Json next = g_desktopSettings;
                next[ctx->k] = ctx->v;
                ctx->ok = StoreDesktopSettings(next);
                SetEvent(ctx->ev);
            });
            HANDLE waits[2] = {g_quittingEv, ctx->ev};
            if (WaitForMultipleObjects(2, waits, FALSE, 5000) != WAIT_OBJECT_0 + 1) return false;
            return ctx->ok;
        },
        [](const Json& state) {
            PostUiTask([state] { if (g_mgrWv) SendWebEvent(g_mgrWv, "fh6-capture-state", state); });
        },
        [](const Json& result) {
            PostUiTask([result] { if (g_mgrWv) SendWebEvent(g_mgrWv, "fh6-handoff", result); });
        });
    g_updateService.init(
        hInst, kResReleaseCert, g_payload.appRoot, g_payload.dataRoot, g_payload.version,
        &g_compHost, &g_wheelStore,
        [](const Json& st) {
            PostUiTask([st] {
                g_tray.setUpdateAvailable(st.get("verified").asBool(false) && st.get("available").asBool(false));
                if (g_mgrWv) SendWebEvent(g_mgrWv, "updates-state", st);
            });
        });

    ReadDesktopSettings();
    PublishLayoutChange();
    g_fh6Manager.restoreFromSettings(g_desktopSettings);

    // 5. Start SimRacingBridge.exe and wait until HTTP /clock is ready
    if (!StartBridgeAndWait()) {
        if (!g_testMode) {
            MessageBoxW(nullptr,
                        Utf8ToWide("遥测采集服务（SimRacingBridge）启动未就绪（端口 " + std::to_string(g_bridgePort) +
                                   " 可能被占用或被安全软件拦截）。叠加层将继续在后台尝试恢复连接。").c_str(),
                        L"SimRacingOverlay", MB_OK | MB_ICONWARNING);
        }
    }

    // 6. Register window classes & create transparent HUD host window
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HudWndProc;
    wc.hInstance = hInst;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(kResAppIcon));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kHudClass;
    RegisterClassExW(&wc);

    WNDCLASSEXW mwc{};
    mwc.cbSize = sizeof(mwc);
    mwc.lpfnWndProc = MgrWndProc;
    mwc.hInstance = hInst;
    mwc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(kResAppIcon));
    mwc.hIconSm = LoadIconW(hInst, MAKEINTRESOURCEW(kResAppIcon));
    mwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    mwc.hbrBackground = CreateSolidBrush(RGB(0x10, 0x11, 0x12));
    mwc.lpszClassName = kMgrClass;
    RegisterClassExW(&mwc);

    WNDCLASSEXW twc{};
    twc.cbSize = sizeof(twc);
    twc.lpfnWndProc = DefWindowProcW;
    twc.hInstance = hInst;
    twc.lpszClassName = kTrayOwnerClass;
    RegisterClassExW(&twc);

    auto ds = EnumerateDisplays();
    auto d = SelectedDisplay(ds);
    g_autoDisplayId = d.id;

    int hx = g_testMode ? -31000 : d.physBounds.left;
    int hy = g_testMode ? -31000 : d.physBounds.top;
    int hw = g_testMode ? 1280 : (d.physBounds.right - d.physBounds.left);
    int hh = g_testMode ? 720 : (d.physBounds.bottom - d.physBounds.top);
    DWORD hudEx = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (!g_testMode) hudEx |= WS_EX_TOPMOST;

    g_hudWnd = CreateWindowExW(hudEx, kHudClass, L"SimRacingOverlay", WS_POPUP,
                               hx, hy, hw, hh, nullptr, nullptr, hInst, nullptr);
    SetLayeredWindowAttributes(g_hudWnd, 0, g_testMode ? 255 : 0, LWA_ALPHA);
    MARGINS fullGlass{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(g_hudWnd, &fullGlass);
    if (g_testMode) {
        ShowWindow(g_hudWnd, SW_SHOWNOACTIVATE);
        g_hudWindowShown = true;
    } else {
        g_hudWindowShown = false;
    }

    // 7. Tray, Global Hotkeys, HUD Taskbar Layer, File Watcher, Timers
    SetTimer(g_hudWnd, TIMER_ASYNC_GC, 500, nullptr);
    SetTimer(g_hudWnd, TIMER_BRIDGE_WATCH, 1500, nullptr);
    if (!g_testMode) {
        g_trayOwnerWnd = CreateWindowExW(WS_EX_TOOLWINDOW, kTrayOwnerClass, L"", WS_POPUP,
                                         0, 0, 0, 0, nullptr, nullptr, hInst, nullptr);
        g_hotkeys.init(g_hudWnd);
        g_hotkeys.loadFromSettings(g_desktopSettings);
        g_tray.init(g_hudWnd, WM_TRAYICON);
        g_tray.setTooltipSuffix(g_hotkeys.editTooltip());
        InitHudLayerHooks();
        SetTimer(g_hudWnd, TIMER_TRAY_WATCHDOG, 1000, nullptr);
        SetTimer(g_hudWnd, TIMER_AUTO_DISPLAY, 300, nullptr);
        SetTimer(g_hudWnd, TIMER_UPDATE_INITIAL, 15000, nullptr);
        SetTimer(g_hudWnd, TIMER_UPDATE_PERIODIC, 6u * 60u * 60u * 1000u, nullptr);
    } else {
        g_hotkeys.init(nullptr);
        g_hotkeys.loadFromSettings(g_desktopSettings);
    }
    StartFileWatcher();

    // Write test info file if requested by offscreen QA harness
    if (g_testMode && !testInfoFile.empty()) {
        Json info = Json::object();
        info["pid"] = static_cast<int64_t>(GetCurrentProcessId());
        info["bridgePid"] = static_cast<int64_t>(g_bridgePid);
        info["bridgePort"] = g_bridgePort;
        info["ipcPort"] = g_ipcServer.port();
        info["ipcToken"] = g_ipcMgrToken;
        info["ipcHudToken"] = g_ipcHudToken;
        info["appRoot"] = WideToUtf8(g_payload.appRoot);
        info["dataRoot"] = WideToUtf8(g_payload.dataRoot);
        WriteTextAtomic(testInfoFile, info.dump(2), false);
    }

    // 8. Persist initial OBS stage before deciding cold-idle vs WebView2 creation
    SaveSceneToLayout(ComputeDesktopScene(g_desktopSettings, d));
    PublishObsState();

    // Non-tray normal launch (or --open-layout) pre-queues manager intent to avoid an initial pause bounce
    if ((!g_trayOnly && !g_testMode) || g_openLayout) {
        g_initialMgrOpened = true;
        g_pendingWake.wantManager = true;
        g_pendingWake.managerPage = g_openLayout ? "layout" : "overview";
        g_pendingWake.activate = !g_noActivate;
    }

    if (g_trayOnly && !g_openLayout && !HasWebViewDemand()) {
        // Cold tray startup: zero msedgewebview2.exe until HUD, Manager, or active VR consumer needs it!
        g_wvState = WvState::Cold;
        g_hudNavigating = false;
        g_hudPaused = false;
        g_hudCtrlVisible = false;
        g_hudPowerMode = "cold";
        if (!g_testMode) {
            SetWindowPos(g_hudWnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            ShowWindow(g_hudWnd, SW_HIDE);
            g_hudWindowShown = false;
        }
        UpdateVrGate();
        SyncNativeTrayPollTimer();
    } else {
        StartWebViewCreation(true);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopBridge();
    if (g_navDoneEv) { CloseHandle(g_navDoneEv); g_navDoneEv = nullptr; }
    if (g_quittingEv) { CloseHandle(g_quittingEv); g_quittingEv = nullptr; }
    if (hMutex) CloseHandle(hMutex);
    CoUninitialize();
    return 0;
}
