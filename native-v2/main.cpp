#include <windows.h>
#include <setupapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <atomic>
#include <string>

#include "webview2_min.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace {

constexpr wchar_t kHudClass[] = L"LixingSimRacingOverlayHudWnd";
constexpr wchar_t kMgrClass[] = L"LixingSimRacingOverlayMgrWnd";
constexpr wchar_t kMutexName[] = L"Local\\Lixing.SimRacingOverlay.SingleInstance";
constexpr UINT WM_TRAYICON = WM_USER + 1;
constexpr UINT WM_SHOW_MGR = WM_USER + 2;
constexpr UINT WM_EXIT_APP = WM_USER + 99;

constexpr UINT ID_TRAY_MGR = 1001;
constexpr UINT ID_TRAY_HUD = 1002;
constexpr UINT ID_TRAY_CLICKTHROUGH = 1003;
constexpr UINT ID_TRAY_STARTUP = 1004;
constexpr UINT ID_TRAY_EXIT = 1005;

constexpr int kResAppIcon = 1;
constexpr int kResPayloadCab = 101;

HINSTANCE g_hInst = nullptr;
HWND g_hudWnd = nullptr;
HWND g_mgrWnd = nullptr;
UINT g_wmTaskbarCreated = 0;
NOTIFYICONDATAW g_nid{};
HANDLE g_bridgeProcess = nullptr;

std::wstring g_runtimeDir;
bool g_hudVisible = true;
bool g_clickThrough = true;

ICoreWebView2Environment* g_wvEnv = nullptr;
ICoreWebView2Controller* g_hudCtrl = nullptr;
ICoreWebView2* g_hudWv = nullptr;
ICoreWebView2Controller* g_mgrCtrl = nullptr;
ICoreWebView2* g_mgrWv = nullptr;
bool g_mgrCreating = false;

std::wstring GetRuntimeDir() {
    wchar_t localApp[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localApp))) {
        std::wstring dir = std::wstring(localApp) + L"\\Lixing\\SimRacingOverlay\\runtime";
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        return dir;
    }
    return L".";
}

UINT CALLBACK CabExtractCallback(PVOID context, UINT notification, UINT_PTR param1, UINT_PTR /*param2*/) {
    if (notification == SPFILENOTIFY_FILEINCABINET) {
        auto* info = reinterpret_cast<FILE_IN_CABINET_INFO_W*>(param1);
        auto* destDir = static_cast<const std::wstring*>(context);
        std::wstring fullPath = *destDir + L"\\" + info->NameInCabinet;
        // Ensure parent directory exists if CAB entry has subdirs
        std::wstring parent = fullPath;
        auto slash = parent.find_last_of(L'\\');
        if (slash != std::wstring::npos) {
            parent.resize(slash);
            SHCreateDirectoryExW(nullptr, parent.c_str(), nullptr);
        }
        wcscpy_s(info->FullTargetName, MAX_PATH, fullPath.c_str());
        return FILEOP_DOIT;
    }
    return NO_ERROR;
}

bool ExtractEmbeddedPayload(HMODULE mod, const std::wstring& destDir) {
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(kResPayloadCab), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(mod, res);
    if (!loaded) return false;
    const void* data = LockResource(loaded);
    DWORD size = SizeofResource(mod, res);
    if (!data || size == 0) return false;

    // Skip extraction if marker matches exact payload size and Bridge exists
    std::wstring markerPath = destDir + L"\\.payload_size";
    std::wstring bridgeExe = destDir + L"\\bin\\SimRacingBridge.exe";
    if (GetFileAttributesW(bridgeExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
        HANDLE mf = CreateFileW(markerPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (mf != INVALID_HANDLE_VALUE) {
            DWORD prevSize = 0, read = 0;
            if (ReadFile(mf, &prevSize, sizeof(prevSize), &read, nullptr) && read == sizeof(prevSize) && prevSize == size) {
                CloseHandle(mf);
                return true;
            }
            CloseHandle(mf);
        }
    }

    std::wstring cabPath = destDir + L"\\payload.cab";
    HANDLE f = CreateFileW(cabPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);

    BOOL ok = SetupIterateCabinetW(cabPath.c_str(), 0, CabExtractCallback, const_cast<std::wstring*>(&destDir));
    DeleteFileW(cabPath.c_str());
    if (ok) {
        HANDLE mf = CreateFileW(markerPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN, nullptr);
        if (mf != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(mf, &size, sizeof(size), &w, nullptr);
            CloseHandle(mf);
        }
    }
    return ok != FALSE;
}

void StartBridgeProcess(const std::wstring& runtimeDir) {
    std::wstring exe = runtimeDir + L"\\bin\\SimRacingBridge.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\"";
    if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr,
                       runtimeDir.c_str(), &si, &pi)) {
        g_bridgeProcess = pi.hProcess;
        CloseHandle(pi.hThread);
    }
}

void StopBridgeProcess() {
    if (g_bridgeProcess) {
        TerminateProcess(g_bridgeProcess, 0);
        WaitForSingleObject(g_bridgeProcess, 1500);
        CloseHandle(g_bridgeProcess);
        g_bridgeProcess = nullptr;
    }
}

bool IsStartupEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    wchar_t val[1024]{};
    DWORD cb = sizeof(val);
    bool exists = (RegQueryValueExW(hKey, L"SimRacingOverlay", nullptr, nullptr, reinterpret_cast<BYTE*>(val), &cb) == ERROR_SUCCESS);
    RegCloseKey(hKey);
    return exists;
}

void SetStartupEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) return;
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(exePath) + L"\" --tray";
        RegSetValueExW(hKey, L"SimRacingOverlay", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(cmd.c_str()),
                       static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hKey, L"SimRacingOverlay");
    }
    RegCloseKey(hKey);
}

class SimpleCtrlHandler : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::atomic<ULONG> ref_{1};
    bool isHud_;
public:
    explicit SimpleCtrlHandler(bool isHud) : isHud_(isHud) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == __uuidof(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* controller) override {
        if (!isHud_) g_mgrCreating = false;
        if (FAILED(hr) || !controller) return S_OK;

        ICoreWebView2* wv = nullptr;
        controller->get_CoreWebView2(&wv);
        if (isHud_) {
            g_hudCtrl = controller; g_hudCtrl->AddRef();
            g_hudWv = wv;
            ICoreWebView2Controller2* ctrl2 = nullptr;
            if (SUCCEEDED(controller->QueryInterface(__uuidof(ICoreWebView2Controller2), reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                ctrl2->put_DefaultBackgroundColor({0, 0, 0, 0});
                ctrl2->Release();
            }
            RECT rc{};
            GetClientRect(g_hudWnd, &rc);
            g_hudCtrl->put_Bounds(rc);
            g_hudCtrl->put_IsVisible(g_hudVisible ? TRUE : FALSE);
            if (g_hudWv) g_hudWv->Navigate(L"http://127.0.0.1:18764/index.html");
        } else {
            g_mgrCtrl = controller; g_mgrCtrl->AddRef();
            g_mgrWv = wv;
            RECT rc{};
            GetClientRect(g_mgrWnd, &rc);
            g_mgrCtrl->put_Bounds(rc);
            g_mgrCtrl->put_IsVisible(TRUE);
            if (g_mgrWv) g_mgrWv->Navigate(L"http://127.0.0.1:18764/manager.html");
        }
        return S_OK;
    }
};

class EnvHandler : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    std::atomic<ULONG> ref_{1};
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == __uuidof(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
            *ppv = this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        if (FAILED(hr) || !env) return S_OK;
        g_wvEnv = env;
        g_wvEnv->AddRef();
        if (g_hudWnd) {
            auto* h = new SimpleCtrlHandler(true);
            g_wvEnv->CreateCoreWebView2Controller(g_hudWnd, h);
            h->Release();
        }
        return S_OK;
    }
};

void ShowManagerWindow(bool activate) {
    if (!g_mgrWnd) {
        g_mgrWnd = CreateWindowExW(0, kMgrClass, L"SimRacingOverlay 管理面板",
                                   WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                   1080, 740, nullptr, nullptr, g_hInst, nullptr);
    }
    ShowWindow(g_mgrWnd, activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    if (activate) SetForegroundWindow(g_mgrWnd);
    if (!g_mgrCtrl && !g_mgrCreating && g_wvEnv) {
        g_mgrCreating = true;
        auto* h = new SimpleCtrlHandler(false);
        g_wvEnv->CreateCoreWebView2Controller(g_mgrWnd, h);
        h->Release();
    }
}

void AddTrayIcon(HWND hwnd) {
    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = LoadIconW(g_hInst, MAKEINTRESOURCEW(kResAppIcon));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"SimRacingOverlay");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

void ShowTrayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_TRAY_MGR, L"打开管理面板");
    AppendMenuW(menu, MF_STRING | (g_hudVisible ? MF_CHECKED : 0), ID_TRAY_HUD, L"显示 HUD 叠层");
    AppendMenuW(menu, MF_STRING | (g_clickThrough ? MF_CHECKED : 0), ID_TRAY_CLICKTHROUGH, L"HUD 点击穿透");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0), ID_TRAY_STARTUP, L"开机启动");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_TRAY_EXIT, L"退出 SimRacingOverlay");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd == ID_TRAY_MGR) {
        ShowManagerWindow(true);
    } else if (cmd == ID_TRAY_HUD) {
        g_hudVisible = !g_hudVisible;
        ShowWindow(g_hudWnd, g_hudVisible ? SW_SHOWNOACTIVATE : SW_HIDE);
        if (g_hudCtrl) g_hudCtrl->put_IsVisible(g_hudVisible ? TRUE : FALSE);
    } else if (cmd == ID_TRAY_CLICKTHROUGH) {
        g_clickThrough = !g_clickThrough;
        LONG_PTR ex = GetWindowLongPtrW(g_hudWnd, GWL_EXSTYLE);
        if (g_clickThrough) ex |= WS_EX_TRANSPARENT; else ex &= ~WS_EX_TRANSPARENT;
        SetWindowLongPtrW(g_hudWnd, GWL_EXSTYLE, ex);
    } else if (cmd == ID_TRAY_STARTUP) {
        SetStartupEnabled(!IsStartupEnabled());
    } else if (cmd == ID_TRAY_EXIT) {
        PostMessageW(hwnd, WM_EXIT_APP, 0, 0);
    }
}

LRESULT CALLBACK HudWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_wmTaskbarCreated && g_wmTaskbarCreated != 0) {
        AddTrayIcon(hwnd);
        return 0;
    }
    switch (msg) {
        case WM_TRAYICON:
            if (lp == WM_LBUTTONDBLCLK) ShowManagerWindow(true);
            else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) ShowTrayMenu(hwnd);
            return 0;
        case WM_SHOW_MGR:
            ShowManagerWindow(wp != 0);
            return 0;
        case WM_SIZE:
            if (g_hudCtrl) {
                RECT rc{}; GetClientRect(hwnd, &rc);
                g_hudCtrl->put_Bounds(rc);
            }
            return 0;
        case WM_EXIT_APP:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            StopBridgeProcess();
            if (g_mgrCtrl) { g_mgrCtrl->Close(); g_mgrCtrl->Release(); g_mgrCtrl = nullptr; }
            if (g_hudCtrl) { g_hudCtrl->Close(); g_hudCtrl->Release(); g_hudCtrl = nullptr; }
            if (g_wvEnv) { g_wvEnv->Release(); g_wvEnv = nullptr; }
            if (g_mgrWnd) DestroyWindow(g_mgrWnd);
            DestroyWindow(hwnd);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

LRESULT CALLBACK MgrWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            if (g_mgrCtrl) {
                RECT rc{}; GetClientRect(hwnd, &rc);
                g_mgrCtrl->put_Bounds(rc);
            }
            return 0;
        case WM_CLOSE:
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR cmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    bool trayOnly = (cmdLine && wcsstr(cmdLine, L"--tray") != nullptr);
    bool noActivate = (cmdLine && wcsstr(cmdLine, L"--open-without-activation") != nullptr);

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kHudClass, nullptr);
        if (existing && !trayOnly) PostMessageW(existing, WM_SHOW_MGR, noActivate ? 0 : 1, 0);
        if (hMutex) CloseHandle(hMutex);
        CoUninitialize();
        return 0;
    }

    g_hInst = hInst;
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_runtimeDir = GetRuntimeDir();

    ExtractEmbeddedPayload(hInst, g_runtimeDir);
    StartBridgeProcess(g_runtimeDir);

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
    mwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    mwc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    mwc.lpszClassName = kMgrClass;
    RegisterClassExW(&mwc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    g_hudWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kHudClass, L"SimRacingOverlay",
        WS_POPUP, 0, 0, sw, sh, nullptr, nullptr, hInst, nullptr);
    SetLayeredWindowAttributes(g_hudWnd, 0, 255, LWA_ALPHA);
    ShowWindow(g_hudWnd, SW_SHOWNOACTIVATE);

    AddTrayIcon(g_hudWnd);

    std::wstring wvData = g_runtimeDir + L"\\wv2";
    auto* envHandler = new EnvHandler();
    CreateSystemWebView2Environment(wvData.c_str(), envHandler);
    envHandler->Release();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    StopBridgeProcess();
    if (hMutex) CloseHandle(hMutex);
    CoUninitialize();
    return 0;
}
