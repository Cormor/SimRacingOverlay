#include "Frame.h"
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <openvr.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace {
void SendStatus(const char* value) {
    std::puts(value);
    std::fflush(stdout);
}

class SteamOverlay {
    vr::IVRSystem* system = nullptr;
    vr::IVROverlay* overlay = nullptr;
    vr::VROverlayHandle_t handle = vr::k_ulOverlayHandleInvalid;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture;
    bool initialized = false;
    bool shown = false;
    uint64_t revision = 0;
    uint32_t anchorRequest = 0;
    vr::HmdMatrix34_t trackingFromHead{};
    sro::Header placement{};
    bool placed = false;
    const char* failure = "steam-unavailable";
    static vr::HmdMatrix34_t ToMatrix(const sro::Pose& p) {
        const auto [x, y, z, w] = p.rotation;
        return {{{
            1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w), p.position.x
        }, {
            2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w), p.position.y
        }, {
            2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y), p.position.z
        }}};
    }

    static vr::HmdMatrix34_t Compose(const vr::HmdMatrix34_t& a, const vr::HmdMatrix34_t& b) {
        vr::HmdMatrix34_t result{};
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 4; ++col) {
                double value = col == 3 ? a.m[row][3] : 0;
                for (int k = 0; k < 3; ++k) value += double(a.m[row][k]) * b.m[k][col];
                result.m[row][col] = sro::ToPosition(value);
            }
        }
        return result;
    }

    bool locate(const sro::Header& header, vr::HmdMatrix34_t& pose) {
        pose = ToMatrix(sro::RelativePose(header));
        if (header.tracking == sro::Head) return true;
        if (anchorRequest != header.anchorRequest) {
            vr::TrackedDevicePose_t head{};
            system->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, &head, 1);
            if (!head.bDeviceIsConnected || !head.bPoseIsValid
                || head.eTrackingResult != vr::TrackingResult_Running_OK) return false;
            trackingFromHead = head.mDeviceToAbsoluteTracking;
            anchorRequest = header.anchorRequest;
        }
        pose = Compose(trackingFromHead, pose);
        return sro::Finite({pose.m[0][3], pose.m[1][3], pose.m[2][3]});
    }

    bool hide() {
        if (!shown) return true;
        if (overlay->HideOverlay(handle) != vr::VROverlayError_None) return false;
        shown = false;
        SendStatus("steam-ready");
        return true;
    }

public:
    ~SteamOverlay() {
        if (overlay && handle) overlay->DestroyOverlay(handle);
        if (initialized) vr::VR_Shutdown();
    }
    const char* error() const { return failure; }
    bool connect() {
        vr::EVRInitError initError{};
        // The overlay is a client of the running compositor. Overlay init can
        // start SteamVR during shutdown and race with another active runtime.
        system = vr::VR_Init(&initError, vr::VRApplication_Background);
        if (initError != vr::VRInitError_None || !system) return false;
        initialized = true;
        overlay = vr::VROverlay();
        if (!overlay || overlay->CreateOverlay("io.github.cormor.simracingoverlay", "SimRacingOverlay", &handle)
                        != vr::VROverlayError_None) {
            failure = "steam-create-failed";
            return false;
        }

        int32_t adapterIndex = -1;
        system->GetDXGIOutputInfo(&adapterIndex);
        ComPtr<IDXGIFactory1> factory;
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<ID3D11Device> device;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = sro::Size;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (adapterIndex < 0 || FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))
            || FAILED(factory->EnumAdapters1(static_cast<UINT>(adapterIndex), &adapter))
            || FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                        nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))
            || FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) {
            failure = "steam-device-failed";
            return false;
        }
        SendStatus("steam-ready");
        return true;
    }
    bool update(const sro::Frame* frame) {
        vr::VREvent_t event{};
        while (overlay->PollNextOverlayEvent(handle, &event, sizeof(event))) {
            if (event.eventType == vr::VREvent_Quit) return false;
            if (event.eventType == vr::VREvent_ProcessQuit && event.data.process.pid == GetCurrentProcessId())
                return false;
        }
        if (!frame) return hide();
        const auto& h = frame->header;
        if (!placed || std::memcmp(&placement.widthMeters, &h.widthMeters, 16) != 0
            || std::memcmp(&placement.rotation, &h.rotation, sizeof(sro::Rotation)) != 0
            || placement.tracking != h.tracking || placement.anchorRequest != h.anchorRequest) {
            vr::HmdMatrix34_t pose{};
            if (!locate(h, pose)) return hide();
            const auto transformed = h.tracking == sro::Fixed
                ? overlay->SetOverlayTransformAbsolute(handle, vr::TrackingUniverseStanding, &pose)
                : overlay->SetOverlayTransformTrackedDeviceRelative(handle, vr::k_unTrackedDeviceIndex_Hmd, &pose);
            if (transformed != vr::VROverlayError_None
                || overlay->SetOverlayWidthInMeters(handle, h.widthMeters) != vr::VROverlayError_None) {
                failure = "steam-texture-failed";
                return false;
            }
            placement = h;
            placed = true;
        }
        if (revision != frame->revision) {
            const vr::Texture_t submission{texture.Get(), vr::TextureType_DirectX, vr::ColorSpace_Gamma};
            context->UpdateSubresource(texture.Get(), 0, nullptr, frame->pixels.data(), sro::RowBytes, 0);
            // Send the upload before SteamVR consumes the shared overlay texture.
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
            SendStatus("steam-submitted");
        }
        return true;
    }
};

// A running OpenXR session keeps its loaded layer through a desktop upgrade.
class LegacyOpenXr {
    struct Header {
        uint32_t signature, mode, bytes;
        float width, x, y, distance;
        uint32_t lease;
    };
    struct Frame {
        ULONGLONG heartbeat;
        uint64_t revision;
        Header header;
        std::array<uint8_t, sro::PixelBytes> pixels;
    };
    static_assert(offsetof(Frame, pixels) == 48);
    static constexpr auto MutexName = L"Local\\SimRacingOverlay.VR.Lock.v1";
    static constexpr auto MappingName = L"Local\\SimRacingOverlay.VR.Frame.v1";
    ULONGLONG retryAt = 0;
    bool reported = false;

    void report(bool present) {
        if (reported == present) return;
        reported = present;
        SendStatus(present ? "openxr-legacy" : "openxr-ready");
    }

public:
    ~LegacyOpenXr() {
        if (!reported) return;
        const sro::Handle mutex(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, MutexName));
        const sro::Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, MappingName));
        if (!mutex || !mapping) return;
        const auto shared = static_cast<Frame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(Frame)));
        if (!shared) return;
        {
            const sro::Lock hold(mutex.get());
            if (hold) shared->heartbeat = 0;
        }
        UnmapViewOfFile(shared);
    }

    void publish(const sro::Frame& frame) {
        const auto now = GetTickCount64();
        if (now < retryAt) return;
        // Hold the old objects only for each write, so we can tell when
        // their last external reader has gone away.
        const sro::Handle mapping(OpenFileMappingW(FILE_MAP_WRITE, FALSE, MappingName));
        if (!mapping) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND) report(false);
            retryAt = now + 500;
            return;
        }
        const sro::Handle mutex(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, MutexName));
        if (!mutex) return;
        const auto shared = static_cast<Frame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(Frame)));
        if (!shared) return;
        bool published = false;
        {
            const sro::Lock hold(mutex.get());
            if (hold) {
                const auto& h = frame.header;
                if (h.lease) {
                    if (reported && shared->header.bytes == sro::PixelBytes) shared->heartbeat = now;
                } else {
                    // v1 only supports the original head-relative pose and dimensions.
                    shared->header = {0x31524f53, sro::OpenXR, h.bytes, std::clamp(h.widthMeters, .15f, 1.2f),
                        std::clamp(h.xMeters, -.65f, .65f), std::clamp(h.yMeters, -.65f, .65f),
                        std::clamp(h.distanceMeters, .65f, 2.f), 0};
                    published = h.bytes == sro::PixelBytes;
                    if (published) shared->pixels = frame.pixels;
                    shared->heartbeat = now;
                    ++shared->revision;
                }
            }
        }
        UnmapViewOfFile(shared);
        if (published) report(true);
    }
};

bool ReadBytes(void* dest, size_t bytes) {
    auto* out = static_cast<char*>(dest);
    while (bytes) {
        DWORD count = 0;
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), out, static_cast<DWORD>(bytes), &count, nullptr) || !count)
            return false;
        out += count;
        bytes -= count;
    }
    return true;
}
}
int main(int argc, char** argv) {
    if (argc != 2 || (std::strcmp(argv[1], "openxr") && std::strcmp(argv[1], "steamvr"))) return 2;
    const bool steam = std::strcmp(argv[1], "steamvr") == 0;
    const sro::Handle mutex(CreateMutexW(nullptr, FALSE, sro::FrameMutex));
    const sro::Handle mapping(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                                sizeof(sro::Frame), sro::FrameMapping));
    if (!mutex || !mapping) return 3;
    auto shared = static_cast<sro::Frame*>(MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(sro::Frame)));
    if (!shared) return 3;

    std::atomic<bool> running{true};
    std::thread steamThread;
    if (steam) steamThread = std::thread([&] {
        auto reader = std::make_unique<sro::Reader>();
        std::unique_ptr<SteamOverlay> overlay;
        ULONGLONG retry = 0;
        while (running) {
            const auto now = GetTickCount64();
            const sro::Frame* frame = reader->read(sro::SteamVR) ? &reader->local : nullptr;
            if (!overlay && frame && now >= retry) {
                overlay = std::make_unique<SteamOverlay>();
                if (!overlay->connect()) {
                    SendStatus(overlay->error());
                    overlay.reset();
                    retry = now + 1200;
                }
            }
            if (overlay && !overlay->update(frame)) {
                SendStatus(overlay->error());
                overlay.reset();
                retry = now + 1200;
            }
            Sleep(15);
        }
    });
    else SendStatus("openxr-ready");

    auto incoming = std::make_unique<sro::Frame>();
    const auto mode = steam ? sro::SteamVR : sro::OpenXR;
    bool hasFrame = false;
    LegacyOpenXr legacy;
    while (ReadBytes(&incoming->header, sizeof(sro::Header))) {
        if (!sro::Valid(incoming->header) || incoming->header.mode != mode) break;
        if (incoming->header.bytes && !ReadBytes(incoming->pixels.data(), sro::PixelBytes)) break;
        if (!steam) legacy.publish(*incoming);
        const sro::Lock lock(mutex.get());
        if (!lock) continue;
        if (incoming->header.lease == 1) {
            if (hasFrame) shared->heartbeat = GetTickCount64();
            continue;
        }
        shared->heartbeat = GetTickCount64();
        ++shared->revision;
        shared->header = incoming->header;
        hasFrame = incoming->header.bytes == sro::PixelBytes;
        if (hasFrame) shared->pixels = incoming->pixels;
    }
    {
        const sro::Lock lock(mutex.get());
        if (lock) shared->heartbeat = 0;
    }
    running = false;
    if (steamThread.joinable()) steamThread.join();
    UnmapViewOfFile(shared);
    return 0;
}
