#include "vr_host_mode.h"
#include "../../src/vr/Frame.h"
#include "common.h"
#include "json.h"
#include "win_sync.h"

#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <openvr.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace sro {
namespace {

void SendVrStatus(const char* value) {
    static WinLock s_stdoutMu;
    WinGuard lk(s_stdoutMu);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut && hOut != INVALID_HANDLE_VALUE) {
        std::string line = std::string(value) + "\n";
        DWORD w = 0;
        WriteFile(hOut, line.data(), static_cast<DWORD>(line.size()), &w, nullptr);
    }
}

void EmitSteamStatus(const char* value) {
    if (!value || !*value) return;
    static WinLock s_steamStatusMu;
    static std::string s_lastSteamStatus;
    WinGuard lk(s_steamStatusMu);
    if (s_lastSteamStatus == value) return;
    s_lastSteamStatus = value;
    SendVrStatus(value);
}

using SteamAlphaTable = std::array<std::array<uint8_t, 256>, 256>;

const SteamAlphaTable& SteamSrgbPremulTable() {
    static const SteamAlphaTable table = [] {
        std::array<double, 256> linear{};
        for (size_t i = 0; i < linear.size(); ++i) {
            const double code = static_cast<double>(i) / 255.0;
            linear[i] = (code <= 0.04045) ? (code / 12.92) : std::pow((code + 0.055) / 1.055, 2.4);
        }
        SteamAlphaTable t{};
        for (size_t a = 0; a < 256; ++a) {
            const double af = static_cast<double>(a) / 255.0;
            for (size_t c = 0; c < 256; ++c) {
                const double pm = linear[c] * af;
                const double enc = (pm <= 0.0031308) ? (12.92 * pm) : (1.055 * std::pow(pm, 1.0 / 2.4) - 0.055);
                t[a][c] = static_cast<uint8_t>(std::lround(enc * 255.0));
            }
        }
        return t;
    }();
    return table;
}

void PremultiplySrgbRgba(uint8_t* out, const uint8_t* rgba, size_t bytes) {
    const auto& table = SteamSrgbPremulTable();
    for (size_t i = 0; i < bytes; i += 4) {
        const uint8_t alpha = rgba[i + 3];
        const auto& row = table[alpha];
        out[i] = row[rgba[i]];
        out[i + 1] = row[rgba[i + 1]];
        out[i + 2] = row[rgba[i + 2]];
        out[i + 3] = alpha;
    }
}

struct DynamicOpenVr {
    using InitFn = uint32_t(VR_CALLTYPE*)(vr::EVRInitError*, vr::EVRApplicationType, const char*);
    using ShutdownFn = void(VR_CALLTYPE*)();
    using GetGenericFn = void*(VR_CALLTYPE*)(const char*, vr::EVRInitError*);
    using ClientCoreFactoryFn = void*(VR_CALLTYPE*)(const char*, int*);

    struct IVRClientCore003 {
        virtual vr::EVRInitError Init(vr::EVRApplicationType eApplicationType, const char* pStartupInfo) = 0;
        virtual void Cleanup() = 0;
        virtual vr::EVRInitError IsInterfaceVersionValid(const char* pchInterfaceVersion) = 0;
        virtual void* GetGenericInterface(const char* pchNameAndVersion, vr::EVRInitError* peError) = 0;
    };

    bool useClientCore = false;
    InitFn initInternal2 = nullptr;
    ShutdownFn shutdownInternal = nullptr;
    GetGenericFn getGenericInterface = nullptr;
    IVRClientCore003* clientCore = nullptr;

    static std::vector<std::wstring> FindSteamVrBinDirs() {
        std::vector<std::wstring> dirs;
        auto pushUnique = [&](const std::wstring& d) {
            if (d.empty()) return;
            if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
        };
        std::wstring self = GetSelfExePath();
        auto slash = self.find_last_of(L"\\/");
        if (slash != std::wstring::npos) pushUnique(self.substr(0, slash));
        std::wstring localApp = GetLocalAppDataDir();
        if (!localApp.empty()) {
            std::string vrpathText;
            if (ReadFileText(localApp + L"\\openvr\\openvrpaths.vrpath", vrpathText, 1024 * 1024)) {
                Json j;
                if (JsonParser::parse(vrpathText, j) && j.get("runtime").isArray()) {
                    for (const auto& r : j.get("runtime").a) {
                        if (r.isString() && !r.s.empty()) pushUnique(Utf8ToWide(r.s) + L"\\bin\\win64");
                    }
                }
            }
        }
        pushUnique(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\SteamVR\\bin\\win64");
        pushUnique(L"C:\\Program Files\\Steam\\steamapps\\common\\SteamVR\\bin\\win64");
        return dirs;
    }

    // Keep loaded OpenVR/SteamVR DLLs pinned for the process lifetime (never unload/reload across retries)
    bool load() {
        static HMODULE s_dll = nullptr;
        static bool s_isClientCore = false;
        static InitFn s_init = nullptr;
        static ShutdownFn s_shutdown = nullptr;
        static GetGenericFn s_getGeneric = nullptr;
        static ClientCoreFactoryFn s_coreFactory = nullptr;

        if (!s_dll) {
            auto dirs = FindSteamVrBinDirs();
            for (const auto& dir : dirs) {
                std::wstring apiPath = dir + L"\\openvr_api.dll";
                if (FileExists(apiPath)) {
                    HMODULE m = LoadLibraryExW(apiPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
                    if (m) {
                        auto i2 = reinterpret_cast<InitFn>(GetProcAddress(m, "VR_InitInternal2"));
                        auto sd = reinterpret_cast<ShutdownFn>(GetProcAddress(m, "VR_ShutdownInternal"));
                        auto gi = reinterpret_cast<GetGenericFn>(GetProcAddress(m, "VR_GetGenericInterface"));
                        if (i2 && sd && gi) {
                            s_dll = m; s_isClientCore = false;
                            s_init = i2; s_shutdown = sd; s_getGeneric = gi;
                            break;
                        }
                        FreeLibrary(m);
                    }
                }
            }
            if (!s_dll) {
                for (const auto& dir : dirs) {
                    std::wstring corePath = dir + L"\\vrclient_x64.dll";
                    if (FileExists(corePath)) {
                        HMODULE m = LoadLibraryExW(corePath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
                        if (m) {
                            auto cf = reinterpret_cast<ClientCoreFactoryFn>(GetProcAddress(m, "VRClientCoreFactory"));
                            if (cf) {
                                s_dll = m; s_isClientCore = true; s_coreFactory = cf;
                                break;
                            }
                            FreeLibrary(m);
                        }
                    }
                }
            }
        }
        if (!s_dll) return false;
        useClientCore = s_isClientCore;
        if (!useClientCore) {
            initInternal2 = s_init;
            shutdownInternal = s_shutdown;
            getGenericInterface = s_getGeneric;
            return true;
        }
        int err = 0;
        clientCore = static_cast<IVRClientCore003*>(s_coreFactory("IVRClientCore_003", &err));
        return clientCore != nullptr;
    }

    vr::EVRInitError init(vr::EVRApplicationType appType) {
        if (useClientCore) return clientCore ? clientCore->Init(appType, nullptr) : vr::VRInitError_Init_Internal;
        vr::EVRInitError e = vr::VRInitError_None;
        initInternal2(&e, appType, nullptr);
        return e;
    }

    void shutdown() {
        if (useClientCore) { if (clientCore) clientCore->Cleanup(); }
        else if (shutdownInternal) shutdownInternal();
    }

    void* getInterface(const char* nameAndVer, vr::EVRInitError* err) {
        if (useClientCore) return clientCore ? clientCore->GetGenericInterface(nameAndVer, err) : nullptr;
        return getGenericInterface ? getGenericInterface(nameAndVer, err) : nullptr;
    }
};

class SteamOverlayHost {
    DynamicOpenVr loader_;
    HMODULE hDxgi_ = nullptr;
    HMODULE hD3d11_ = nullptr;
    vr::IVRSystem* system = nullptr;
    vr::IVROverlay* overlay = nullptr;
    vr::VROverlayHandle_t handle = vr::k_ulOverlayHandleInvalid;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture;
    std::vector<uint8_t> premulBuf_;
    bool initialized = false;
    bool shown = false;
    uint64_t revision = 0;
    uint32_t anchorRequest = 0;
    vr::HmdMatrix34_t trackingFromHead{};
    Header placement{};
    bool placed = false;
    const char* failure = "steam-unavailable";

    static vr::HmdMatrix34_t ToMatrix(const Pose& p) {
        const auto [x, y, z, w] = p.rotation;
        return {{{
            1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), p.position.x
        }, {
            2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), p.position.y
        }, {
            2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), p.position.z
        }}};
    }

    static vr::HmdMatrix34_t Compose(const vr::HmdMatrix34_t& a, const vr::HmdMatrix34_t& b) {
        vr::HmdMatrix34_t result{};
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 4; ++col) {
                double value = col == 3 ? a.m[row][3] : 0;
                for (int k = 0; k < 3; ++k) value += double(a.m[row][k]) * b.m[k][col];
                result.m[row][col] = ToPosition(value);
            }
        }
        return result;
    }

    bool locate(const Header& header, vr::HmdMatrix34_t& pose) {
        pose = ToMatrix(RelativePose(header));
        if (header.tracking == Head) return true;
        if (anchorRequest != header.anchorRequest) {
            vr::TrackedDevicePose_t head{};
            system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, &head, 1);
            if (!head.bDeviceIsConnected || !head.bPoseIsValid ||
                head.eTrackingResult != vr::TrackingResult_Running_OK) return false;
            trackingFromHead = head.mDeviceToAbsoluteTracking;
            anchorRequest = header.anchorRequest;
        }
        pose = Compose(trackingFromHead, pose);
        return Finite({pose.m[0][3], pose.m[1][3], pose.m[2][3]});
    }

    bool hide() {
        if (!shown) return true;
        if (overlay->HideOverlay(handle) != vr::VROverlayError_None) return false;
        shown = false;
        EmitSteamStatus("steam-ready");
        return true;
    }

public:
    ~SteamOverlayHost() {
        if (overlay && handle) overlay->DestroyOverlay(handle);
        if (initialized) loader_.shutdown();
        texture.Reset();
        context.Reset();
        if (hD3d11_) FreeLibrary(hD3d11_);
        if (hDxgi_) FreeLibrary(hDxgi_);
    }
    const char* error() const { return failure; }

    bool connect() {
        if (!loader_.load()) return false;
        vr::EVRInitError initError = loader_.init(vr::VRApplication_Background);
        if (initError != vr::VRInitError_None) return false;
        initialized = true;

        vr::EVRInitError sysErr{};
        system = static_cast<vr::IVRSystem*>(loader_.getInterface(vr::IVRSystem_Version, &sysErr));
        if (sysErr != vr::VRInitError_None || !system) return false;

        vr::EVRInitError ovErr{};
        overlay = static_cast<vr::IVROverlay*>(loader_.getInterface(vr::IVROverlay_Version, &ovErr));
        if (ovErr != vr::VRInitError_None || !overlay ||
            overlay->CreateOverlay("io.github.cormor.simracingoverlay", "SimRacingOverlay", &handle) != vr::VROverlayError_None) {
            failure = "steam-create-failed";
            return false;
        }
        overlay->SetOverlayFlag(handle, vr::VROverlayFlags_IsPremultiplied, true);
        premulBuf_.resize(PixelBytes);

        hDxgi_ = LoadLibraryW(L"dxgi.dll");
        hD3d11_ = LoadLibraryW(L"d3d11.dll");
        using CreateDxgiFn = HRESULT(WINAPI*)(REFIID, void**);
        using CreateD3dFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
        auto fnDxgi = hDxgi_ ? reinterpret_cast<CreateDxgiFn>(GetProcAddress(hDxgi_, "CreateDXGIFactory1")) : nullptr;
        auto fnD3d = hD3d11_ ? reinterpret_cast<CreateD3dFn>(GetProcAddress(hD3d11_, "D3D11CreateDevice")) : nullptr;

        int32_t adapterIndex = -1;
        system->GetDXGIOutputInfo(&adapterIndex);
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<ID3D11Device> device;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = Size;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (!fnDxgi || !fnD3d || adapterIndex < 0 ||
            FAILED(fnDxgi(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapters1(static_cast<UINT>(adapterIndex), &adapter)) ||
            FAILED(fnD3d(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                         nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) ||
            FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
            failure = "steam-device-failed";
            return false;
        }
        EmitSteamStatus("steam-ready");
        return true;
    }

    bool update(const Frame* frame) {
        vr::VREvent_t event{};
        while (overlay->PollNextOverlayEvent(handle, &event, sizeof(event))) {
            if (event.eventType == vr::VREvent_Quit) return false;
            if (event.eventType == vr::VREvent_ProcessQuit && event.data.process.pid == GetCurrentProcessId()) return false;
        }
        if (!frame) return hide();
        const auto& h = frame->header;
        if (!placed || std::memcmp(&placement.widthMeters, &h.widthMeters, 16) != 0 ||
            std::memcmp(&placement.rotation, &h.rotation, sizeof(Rotation)) != 0 ||
            placement.tracking != h.tracking || placement.anchorRequest != h.anchorRequest) {
            vr::HmdMatrix34_t pose{};
            if (!locate(h, pose)) return hide();
            const auto transformed = h.tracking == Fixed
                ? overlay->SetOverlayTransformAbsolute(handle, vr::TrackingUniverseStanding, &pose)
                : overlay->SetOverlayTransformTrackedDeviceRelative(handle, vr::k_unTrackedDeviceIndex_Hmd, &pose);
            if (transformed != vr::VROverlayError_None ||
                overlay->SetOverlayWidthInMeters(handle, h.widthMeters) != vr::VROverlayError_None) {
                failure = "steam-texture-failed";
                return false;
            }
            placement = h;
            placed = true;
        }
        if (revision != frame->revision) {
            const vr::Texture_t submission{texture.Get(), vr::TextureType_DirectX, vr::ColorSpace_Gamma};
            PremultiplySrgbRgba(premulBuf_.data(), frame->pixels.data(), PixelBytes);
            context->UpdateSubresource(texture.Get(), 0, nullptr, premulBuf_.data(), RowBytes, 0);
            context->Flush();
            if (overlay->SetOverlayTexture(handle, &submission) != vr::VROverlayError_None) {
                failure = "steam-texture-failed";
                return false;
            }
            revision = frame->revision;
        }
        if (!shown) {
            if (overlay->ShowOverlay(handle) != vr::VROverlayError_None) return false;
            shown = true;
            EmitSteamStatus("steam-submitted");
        }
        return true;
    }
};

class LegacyOpenXrPub {
    struct LegacyHeader {
        uint32_t signature, mode, bytes;
        float width, x, y, distance;
        uint32_t lease;
    };
    struct LegacyFrame {
        ULONGLONG heartbeat;
        uint64_t revision;
        LegacyHeader header;
        std::array<uint8_t, PixelBytes> pixels;
    };
    static constexpr auto MutexName = L"Local\\SimRacingOverlay.VR.Lock.v1";
    static constexpr auto MappingName = L"Local\\SimRacingOverlay.VR.Frame.v1";
    ULONGLONG retryAt = 0;
    bool reported = false;

public:
    static bool ProbeMappingPresent() {
        const Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, MappingName));
        return static_cast<bool>(mapping);
    }

    ~LegacyOpenXrPub() {
        if (!reported) return;
        const Handle mutex(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, MutexName));
        const Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, MappingName));
        if (!mutex || !mapping) return;
        const auto shared = static_cast<LegacyFrame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(LegacyFrame)));
        if (!shared) return;
        { const Lock hold(mutex.get()); if (hold) shared->heartbeat = 0; }
        UnmapViewOfFile(shared);
    }

    bool publish(const Frame& frame) {
        const auto now = GetTickCount64();
        if (now < retryAt) return reported;
        const Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, MappingName));
        if (!mapping) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) reported = false;
            retryAt = now + 500;
            return reported;
        }
        const Handle mutex(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, MutexName));
        if (!mutex) return reported;
        const auto shared = static_cast<LegacyFrame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(LegacyFrame)));
        if (!shared) return reported;
        bool published = false;
        {
            const Lock hold(mutex.get());
            if (hold) {
                const auto& h = frame.header;
                if (h.lease) {
                    if (reported && shared->header.bytes == PixelBytes) shared->heartbeat = now;
                } else {
                    shared->header = {0x31524f53, OpenXR, h.bytes, std::clamp(h.widthMeters, .15f, 1.2f),
                        std::clamp(h.xMeters, -.65f, .65f), std::clamp(h.yMeters, -.65f, .65f),
                        std::clamp(h.distanceMeters, .65f, 2.f), 0};
                    published = h.bytes == PixelBytes;
                    if (published) shared->pixels = frame.pixels;
                    shared->heartbeat = now;
                    ++shared->revision;
                }
            }
        }
        UnmapViewOfFile(shared);
        if (published) reported = true;
        return reported;
    }
};

bool ReadStdinExact(void* dest, size_t bytes) {
    auto* out = static_cast<char*>(dest);
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    while (bytes) {
        DWORD count = 0;
        if (!ReadFile(hIn, out, static_cast<DWORD>(bytes), &count, nullptr) || !count) return false;
        out += count;
        bytes -= count;
    }
    return true;
}

}  // namespace

int RunVrHostMode(const char* modeStr) {
    if (!modeStr || (std::strcmp(modeStr, "openxr") != 0 && std::strcmp(modeStr, "steamvr") != 0)) return 2;
    const bool steam = std::strcmp(modeStr, "steamvr") == 0;
    const Handle mutex(CreateMutexW(nullptr, FALSE, FrameMutex));
    const Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                            sizeof(Frame), FrameMapping));
    if (!mutex || !mapping) return 3;
    auto shared = static_cast<Frame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(Frame)));
    if (!shared) return 3;

    std::atomic<bool> running{true};
    const Handle stopEv(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    HANDLE steamThread = nullptr;
    HANDLE openXrThread = nullptr;
    Handle consumerMapping;
    Handle wakeEv;
    ConsumerState* consumerShared = nullptr;

    // Single mutex-protected OpenXR phase aggregator (eliminates races between v2 beacon and legacy v1 mapping)
    struct OpenXrPhaseState {
        WinLock mu;
        bool v2Active = false;
        bool legacyActive = false;
        std::string lastPhase;
    } openXrState;

    auto updateOpenXrPhase = [&](bool updateV2, bool v2Val, bool updateLegacy, bool legacyVal) {
        std::string nextPhase;
        bool transitionedToIdle = false;
        {
            WinGuard lk(openXrState.mu);
            bool prevActive = openXrState.v2Active || openXrState.legacyActive;
            if (updateV2) openXrState.v2Active = v2Val;
            if (updateLegacy) openXrState.legacyActive = legacyVal;
            bool curActive = openXrState.v2Active || openXrState.legacyActive;
            if (openXrState.v2Active) nextPhase = "openxr-active";
            else if (openXrState.legacyActive) nextPhase = "openxr-legacy";
            else nextPhase = "openxr-ready";
            if (nextPhase == openXrState.lastPhase) return;
            transitionedToIdle = (prevActive && !curActive);
            openXrState.lastPhase = nextPhase;
        }
        if (transitionedToIdle) {
            DWORD wr = WaitForSingleObject(mutex.get(), 100);
            if (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED) {
                shared->heartbeat = 0;
                ReleaseMutex(mutex.get());
            }
        }
        SendVrStatus(nextPhase.c_str());
    };

    if (steam) {
        steamThread = StartWinThread([&running, hStop = stopEv.get()] {
            auto reader = std::make_unique<Reader>();
            std::unique_ptr<SteamOverlayHost> overlay;
            ULONGLONG retry = 0;
            while (running) {
                const auto now = GetTickCount64();
                const Frame* frame = reader->read(SteamVR) ? &reader->local : nullptr;
                // Probe SteamVR independently (VRApplication_Background never launches SteamVR)
                // so a running SteamVR consumer wakes the desktop HUD without requiring a pre-existing frame.
                if (!overlay && now >= retry) {
                    overlay = std::make_unique<SteamOverlayHost>();
                    if (!overlay->connect()) {
                        EmitSteamStatus(overlay->error());
                        overlay.reset();
                        retry = now + 1500;
                    }
                }
                if (overlay && !overlay->update(frame)) {
                    EmitSteamStatus(overlay->error());
                    overlay.reset();
                    retry = now + 1500;
                }
                DWORD waitMs = overlay ? 15u : 1500u;
                if (hStop) {
                    if (WaitForSingleObject(hStop, waitMs) == WAIT_OBJECT_0) break;
                } else {
                    Sleep(waitMs);
                }
            }
        });
    } else {
        consumerMapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                 sizeof(ConsumerState), OpenXrConsumerMapping));
        const DWORD mapErr = GetLastError();
        if (consumerMapping) {
            consumerShared = static_cast<ConsumerState*>(
                MapViewOfFile(consumerMapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(ConsumerState)));
            // NEVER zero if ERROR_ALREADY_EXISTS (an OpenXR game may already be pulsing it!)
            if (consumerShared && mapErr != ERROR_ALREADY_EXISTS) {
                std::memset(consumerShared, 0, sizeof(ConsumerState));
            }
        }
        wakeEv.reset(CreateEventW(nullptr, FALSE, FALSE, OpenXrWakeEvent));

        auto checkV2Active = [&]() -> bool {
            if (!consumerShared) return false;
            const LONG64 ts = InterlockedCompareExchange64(&consumerShared->lastActiveMs, 0, 0);
            if (ts <= 0) return false;
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG last = static_cast<ULONGLONG>(ts);
            return now >= last && (now - last) <= ConsumerLeaseMs;
        };
        const bool initV2 = checkV2Active();
        const bool initLegacy = LegacyOpenXrPub::ProbeMappingPresent();
        updateOpenXrPhase(true, initV2, true, initLegacy);

        openXrThread = StartWinThread([&running, hStop = stopEv.get(), hWake = wakeEv.get(), &checkV2Active, &updateOpenXrPhase] {
            while (running) {
                const bool v2 = checkV2Active();
                const bool leg = LegacyOpenXrPub::ProbeMappingPresent();
                updateOpenXrPhase(true, v2, true, leg);
                const DWORD waitMs = v2 ? 500u : 1500u;
                if (hStop && hWake) {
                    HANDLE hs[2] = {hStop, hWake};
                    DWORD wr = WaitForMultipleObjects(2, hs, FALSE, waitMs);
                    if (wr == WAIT_OBJECT_0) break;
                } else if (hStop) {
                    if (WaitForSingleObject(hStop, waitMs) == WAIT_OBJECT_0) break;
                } else {
                    Sleep(waitMs);
                }
            }
        });
    }

    auto incoming = std::make_unique<Frame>();
    const auto mode = steam ? SteamVR : OpenXR;
    bool hasFrame = false;
    LegacyOpenXrPub legacy;
    while (ReadStdinExact(&incoming->header, sizeof(Header))) {
        if (!Valid(incoming->header) || incoming->header.mode != mode) break;
        if (incoming->header.bytes && !ReadStdinExact(incoming->pixels.data(), PixelBytes)) break;
        if (!steam) {
            const bool legActive = legacy.publish(*incoming);
            updateOpenXrPhase(false, false, true, legActive);
        }
        const Lock lock(mutex.get());
        if (!lock) continue;
        if (incoming->header.lease == 1) {
            if (hasFrame) shared->heartbeat = GetTickCount64();
            continue;
        }
        shared->heartbeat = GetTickCount64();
        ++shared->revision;
        shared->header = incoming->header;
        hasFrame = incoming->header.bytes == PixelBytes;
        if (hasFrame) shared->pixels = incoming->pixels;
    }
    {
        DWORD wr = WaitForSingleObject(mutex.get(), 100);
        if (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED) {
            shared->heartbeat = 0;
            ReleaseMutex(mutex.get());
        }
    }
    running = false;
    if (stopEv) SetEvent(stopEv.get());
    if (steamThread) {
        WaitForSingleObject(steamThread, 3000);
        CloseHandle(steamThread);
    }
    if (openXrThread) {
        WaitForSingleObject(openXrThread, 3000);
        CloseHandle(openXrThread);
    }
    if (consumerShared) UnmapViewOfFile(consumerShared);
    UnmapViewOfFile(shared);
    return 0;
}

}  // namespace sro
