#include "Frame.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi.h>
#include <wrl/client.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <algorithm>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
// Non-blocking consumer activity beacon so SimRacingOverlay only renders/uploads VR frames
// when an actual supported OpenXR session is active in a game process.
class ConsumerBeacon {
    std::mutex initLock;
    sro::Handle mapping;
    sro::Handle wakeEvent;
    sro::ConsumerState* shared = nullptr;
    ULONGLONG retryAt = 0;

    sro::ConsumerState* ensure() {
        if (shared) return shared;
        const auto now = GetTickCount64();
        const std::lock_guard guard(initLock);
        if (shared || now < retryAt) return shared;
        retryAt = now + 500;
        if (!mapping) {
            // CreateFileMappingW with ERROR_ALREADY_EXISTS preserves existing content; never zero!
            mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                sizeof(sro::ConsumerState), sro::OpenXrConsumerMapping));
        }
        if (!wakeEvent) {
            wakeEvent.reset(CreateEventW(nullptr, FALSE, FALSE, sro::OpenXrWakeEvent));
        }
        if (mapping && !shared) {
            shared = static_cast<sro::ConsumerState*>(
                MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, sizeof(sro::ConsumerState)));
        }
        return shared;
    }

public:
    ~ConsumerBeacon() {
        if (shared) {
            UnmapViewOfFile(shared);
            shared = nullptr;
        }
    }

    void pulse(ULONGLONG& lastBeatMs, bool force = false) {
        auto* st = ensure();
        if (!st) return;
        const auto now = GetTickCount64();
        const LONG64 cur = InterlockedCompareExchange64(&st->lastActiveMs, 0, 0);
        if (force || cur == 0 || (now >= lastBeatMs && (now - lastBeatMs) >= 250)) {
            InterlockedExchange64(&st->lastActiveMs, static_cast<LONG64>(now));
            lastBeatMs = now;
            if (wakeEvent) SetEvent(wakeEvent.get());
        }
    }

    void clear() {
        auto* st = ensure();
        if (!st) return;
        InterlockedExchange64(&st->lastActiveMs, 0);
        if (wakeEvent) SetEvent(wakeEvent.get());
    }
};

ConsumerBeacon consumerBeacon;

template<typename T>
T Load(PFN_xrGetInstanceProcAddr get, XrInstance instance, const char* name) {
    PFN_xrVoidFunction function = nullptr;
    return XR_SUCCEEDED(get(instance, name, &function)) ? reinterpret_cast<T>(function) : nullptr;
}

struct Instance {
    PFN_xrGetInstanceProcAddr get;
    PFN_xrDestroyInstance destroy;
    PFN_xrCreateSession createSession;
    PFN_xrGetSystemProperties properties;
    PFN_xrPollEvent poll;
    bool pimaxQuadRefresh = false;
};

struct Dispatch {
    PFN_xrDestroySession destroy;
    PFN_xrEndFrame end;
    PFN_xrCreateReferenceSpace createSpace;
    PFN_xrDestroySpace destroySpace;
    PFN_xrLocateSpace locateSpace;
    PFN_xrEnumerateSwapchainFormats formats;
    PFN_xrCreateSwapchain createSwapchain;
    PFN_xrDestroySwapchain destroySwapchain;
    PFN_xrEnumerateSwapchainImages images;
    PFN_xrAcquireSwapchainImage acquire;
    PFN_xrWaitSwapchainImage wait;
    PFN_xrReleaseSwapchainImage release;

    Dispatch(PFN_xrGetInstanceProcAddr get, XrInstance instance) :
#define NEXT(member, name) member(Load<PFN_##name>(get, instance, #name))
        NEXT(destroy, xrDestroySession), NEXT(end, xrEndFrame),
        NEXT(createSpace, xrCreateReferenceSpace), NEXT(destroySpace, xrDestroySpace), NEXT(locateSpace, xrLocateSpace),
        NEXT(formats, xrEnumerateSwapchainFormats), NEXT(createSwapchain, xrCreateSwapchain),
        NEXT(destroySwapchain, xrDestroySwapchain), NEXT(images, xrEnumerateSwapchainImages),
        NEXT(acquire, xrAcquireSwapchainImage), NEXT(wait, xrWaitSwapchainImage), NEXT(release, xrReleaseSwapchainImage) {}
#undef NEXT
    bool canDraw() const {
        return createSpace && destroySpace && formats && createSwapchain && destroySwapchain && images && acquire && wait && release;
    }
};

sro::Pose FromXr(XrPosef pose) {
    return {{pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w},
            {pose.position.x, pose.position.y, pose.position.z}};
}

XrPosef ToXr(sro::Pose pose) {
    const auto [x, y, z, w] = pose.rotation;
    return {{x, y, z, w}, {pose.position.x, pose.position.y, pose.position.z}};
}

using AlphaTable = std::array<std::array<uint8_t, 256>, 256>;

AlphaTable MakeAlphaTable(bool srgb) {
    std::array<double, 256> linear{};
    for (size_t i = 0; i < linear.size(); ++i) {
        const auto code = double(i) / 255;
        linear[i] = code <= .04045 ? code / 12.92 : std::pow((code + .055) / 1.055, 2.4);
    }
    AlphaTable table{};
    for (size_t a = 0; a < table.size(); ++a) {
        for (size_t c = 0; c < table[a].size(); ++c) {
            const auto premultiplied = linear[c] * (double(a) / 255);
            const auto encoded = !srgb ? premultiplied : premultiplied <= .0031308
                ? 12.92 * premultiplied : 1.055 * std::pow(premultiplied, 1 / 2.4) - .055;
            table[a][c] = static_cast<uint8_t>(std::lround(encoded * 255));
        }
    }
    return table;
}

const AlphaTable& AlphaLookup(bool srgb) {
    if (srgb) {
        static const auto table = MakeAlphaTable(true);
        return table;
    }
    static const auto table = MakeAlphaTable(false);
    return table;
}

void PrepareCompositionPixels(uint8_t* out, const uint8_t* rgba, size_t bytes, bool srgb, bool bgra) {
    const auto& table = AlphaLookup(srgb);
    const size_t red = bgra ? 2 : 0;
    const size_t blue = bgra ? 0 : 2;
    for (size_t i = 0; i < bytes; i += 4) {
        const auto alpha = rgba[i + 3];
        const auto& colors = table[alpha];
        out[i + red] = colors[rgba[i]];
        out[i + 1] = colors[rgba[i + 1]];
        out[i + blue] = colors[rgba[i + 2]];
        out[i + 3] = alpha;
    }
}

struct Upload {
    ComPtr<ID3D12Resource> buffer;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> command;
    uint64_t done = 0;
    uint64_t revision = 0;
};

class Session {
public:
    const XrSession handle;
    const XrInstance owner;
    const Dispatch next;
    std::mutex guard;
    bool destroyed = false;
    uint32_t maxLayers = 0;
    const bool d3d12;
    const bool refreshEveryFrame;
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11DeviceContext> ctx11;
    ComPtr<ID3D11Multithread> multithread;
    ComPtr<ID3D12Device> device12;
    ComPtr<ID3D12CommandQueue> queue12;
    Session(XrSession handle, XrInstance owner, Dispatch next, const XrGraphicsBindingD3D11KHR* b11,
            const XrGraphicsBindingD3D12KHR* b12, bool refreshEveryFrame) :
        handle(handle), owner(owner), next(next), d3d12(b12 != nullptr), refreshEveryFrame(refreshEveryFrame),
        device11(b11 ? b11->device : nullptr), device12(b12 ? b12->device : nullptr), queue12(b12 ? b12->queue : nullptr) {}

private:
    XrSpace space = XR_NULL_HANDLE;
    XrSpace localSpace = XR_NULL_HANDLE;
    uint32_t anchorRequest = 0;
    bool anchorValid = false;
    sro::Pose localFromHead;
    std::vector<XrEventDataReferenceSpaceChangePending> spaceChanges;
    XrSwapchain swapchain = XR_NULL_HANDLE;
    DXGI_FORMAT dxgi = DXGI_FORMAT_UNKNOWN;
    std::vector<XrSwapchainImageD3D11KHR> images11;
    std::vector<XrSwapchainImageD3D12KHR> images12;
    std::unique_ptr<std::array<uint8_t, sro::PixelBytes>> compositionPixels;
    uint64_t compositionRevision = 0;
    bool srgb = false;
    bool bgra = false;
    sro::Reader reader;
    std::array<Upload, 3> uploads;
    ComPtr<ID3D12Fence> fence;
    sro::Handle fenceEvent;
    uint64_t lastFence = 0;
    uint64_t lastRevision = 0;
    uint32_t acquired = 0;
    bool acquisitionPending = false;
    bool initialized = false;
    bool unusable = false;
    bool submitted = false;
    sro::Header displayed{};
    std::vector<const XrCompositionLayerBaseHeader*> layers;

    void updateLocalOrigin(XrTime time) {
        auto change = spaceChanges.begin();
        while (change != spaceChanges.end() && change->changeTime <= time) {
            if (anchorValid) {
                const auto previousFromNew = FromXr(change->poseInPreviousSpace);
                anchorValid = change->poseValid && sro::UnitRotation(previousFromNew.rotation)
                    && sro::Finite(previousFromNew.position);
                if (anchorValid) {
                    localFromHead = sro::Compose(sro::Inverse(previousFromNew), localFromHead);
                    anchorValid = sro::Finite(localFromHead.position);
                }
            }
            ++change;
        }
        spaceChanges.erase(spaceChanges.begin(), change);
    }

    bool locateQuad(XrTime time, const sro::Header& header, XrCompositionLayerQuad& quad) {
        auto pose = sro::RelativePose(header);
        quad.space = space;
        if (header.tracking == sro::Fixed) {
            if (!next.locateSpace) return false;
            if (!localSpace) {
                XrReferenceSpaceCreateInfo local{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
                local.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
                local.poseInReferenceSpace.orientation.w = 1;
                if (next.createSpace(handle, &local, &localSpace) != XR_SUCCESS) return false;
            }
            if (anchorRequest != header.anchorRequest) {
                XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
                constexpr auto tracked = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT
                    | XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
                if (next.locateSpace(space, localSpace, time, &location) != XR_SUCCESS
                    || (location.locationFlags & tracked) != tracked) return false;
                const auto located = FromXr(location.pose);
                if (!sro::UnitRotation(located.rotation) || !sro::Finite(located.position)) return false;
                localFromHead = located;
                anchorRequest = header.anchorRequest;
                anchorValid = true;
            }
            if (!anchorValid) return false;
            pose = sro::Compose(localFromHead, pose);
            quad.space = localSpace;
        }
        if (!sro::Finite(pose.position)) return false;
        quad.pose = ToXr(pose);
        return true;
    }

    bool prepare12() {
        if (!device12 || !queue12 || queue12->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return false;
        fenceEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!fenceEvent || FAILED(device12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        D3D12_HEAP_PROPERTIES props{};
        props.Type = D3D12_HEAP_TYPE_UPLOAD;
        props.CreationNodeMask = props.VisibleNodeMask = std::max(1u, queue12->GetDesc().NodeMask);
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = sro::PixelBytes;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (auto& upload : uploads) {
            if (FAILED(device12->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload.buffer)))
                || FAILED(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&upload.allocator)))
                || FAILED(device12->CreateCommandList(queue12->GetDesc().NodeMask, D3D12_COMMAND_LIST_TYPE_DIRECT,
                    upload.allocator.Get(), nullptr, IID_PPV_ARGS(&upload.command)))
                || FAILED(upload.command->Close())) return false;
        }
        return true;
    }

    bool setup() {
        uint32_t count = 0;
        if (XR_FAILED(next.formats(handle, 0, &count, nullptr)) || !count) return false;
        std::vector<int64_t> formats(count);
        if (XR_FAILED(next.formats(handle, count, &count, formats.data()))) return false;
        const DXGI_FORMAT preferred[] = {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,
                                          DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
        for (auto f : preferred) {
            if (std::find(formats.begin(), formats.end(), f) != formats.end()) {
                dxgi = f;
                break;
            }
        }
        if (dxgi == DXGI_FORMAT_UNKNOWN) return false;
        srgb = dxgi == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || dxgi == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        bgra = dxgi == DXGI_FORMAT_B8G8R8A8_UNORM || dxgi == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
        compositionPixels = std::make_unique<std::array<uint8_t, sro::PixelBytes>>();

        if (d3d12) {
            if (!prepare12()) return false;
        } else {
            if (!device11) return false;
            device11->GetImmediateContext(&ctx11);
            if (!ctx11) return false;
            ctx11.As(&multithread);
        }

        XrReferenceSpaceCreateInfo view{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        view.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
        view.poseInReferenceSpace.orientation.w = 1;
        if (next.createSpace(handle, &view, &space) != XR_SUCCESS) return false;

        XrSwapchainCreateInfo desc{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        desc.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        desc.format = dxgi;
        desc.width = desc.height = sro::Size;
        desc.sampleCount = desc.faceCount = desc.arraySize = desc.mipCount = 1;
        if (next.createSwapchain(handle, &desc, &swapchain) != XR_SUCCESS) return false;
        if (next.images(swapchain, 0, &count, nullptr) != XR_SUCCESS || !count) return false;
        if (d3d12) {
            images12.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
            return next.images(swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images12.data())) == XR_SUCCESS;
        }
        images11.resize(count, {XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR});
        return next.images(swapchain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images11.data())) == XR_SUCCESS;
    }

    Upload* availableUpload() {
        const uint64_t completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX) return nullptr;
        for (auto& upload : uploads) if (upload.done <= completed) return &upload;
        return nullptr;
    }

    const uint8_t* framePixels() {
        const auto& frame = reader.local;
        // Convert straight sRGB before texture filtering. Cache per HUD frame,
        // including on runtimes that require submitting it again each XR frame.
        if (frame.revision != compositionRevision) {
            PrepareCompositionPixels(compositionPixels->data(), frame.pixels.data(), sro::PixelBytes, srgb, bgra);
            compositionRevision = frame.revision;
        }
        return compositionPixels->data();
    }

    bool copy12(Upload& upload) {
        if (acquired >= images12.size()) return false;
        if (upload.revision != reader.local.revision) {
            void* mapped = nullptr;
            const D3D12_RANGE noReads{0, 0};
            if (FAILED(upload.buffer->Map(0, &noReads, &mapped))) return false;
            std::memcpy(mapped, framePixels(), sro::PixelBytes);
            const D3D12_RANGE writes{0, sro::PixelBytes};
            upload.buffer->Unmap(0, &writes);
            upload.revision = reader.local.revision;
        }
        if (FAILED(upload.allocator->Reset()) || FAILED(upload.command->Reset(upload.allocator.Get(), nullptr))) return false;

        auto* destination = images12[acquired].texture;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {destination, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_RENDER_TARGET,
                              D3D12_RESOURCE_STATE_COPY_DEST};
        upload.command->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = upload.buffer.Get();
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Footprint = {dxgi, sro::Size, sro::Size, 1, sro::RowBytes};
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = destination;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        upload.command->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        upload.command->ResourceBarrier(1, &barrier);
        if (FAILED(upload.command->Close())) return false;
        ID3D12CommandList* commands[] = {upload.command.Get()};
        queue12->ExecuteCommandLists(1, commands);
        if (FAILED(queue12->Signal(fence.Get(), lastFence + 1))) return false;
        upload.done = ++lastFence;
        return true;
    }

    bool copy11(const uint8_t* pixels) {
        if (acquired >= images11.size()) return false;
        if (multithread) multithread->Enter();
        ctx11->UpdateSubresource(images11[acquired].texture, 0, nullptr, pixels, sro::RowBytes, 0);
        if (multithread) multithread->Leave();
        return true;
    }

    void uploadFrame() {
        const auto& frame = reader.local;
        // PiOpenXR can flicker when a changing HUD releases its quad texture
        // less often than the display frames. Refresh the released image on
        // each frame for this runtime, reusing the latest desktop pixels.
        if (!refreshEveryFrame && frame.revision == lastRevision) return;
        auto* upload = d3d12 ? availableUpload() : nullptr;
        if (d3d12 && !upload) return;
        if (!acquisitionPending) {
            const XrSwapchainImageAcquireInfo info{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            if (next.acquire(swapchain, &info, &acquired) != XR_SUCCESS) return;
            acquisitionPending = true;
        }
        const XrSwapchainImageWaitInfo waitInfo{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, 0};
        const auto waitResult = next.wait(swapchain, &waitInfo);
        if (waitResult == XR_TIMEOUT_EXPIRED) return;
        if (waitResult != XR_SUCCESS) { unusable = true; return; }
        const bool written = d3d12 ? copy12(*upload) : copy11(framePixels());
        const XrSwapchainImageReleaseInfo releaseInfo{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        acquisitionPending = false;
        const auto released = next.release(swapchain, &releaseInfo);
        if (!written || released != XR_SUCCESS) { unusable = true; return; }
        displayed = frame.header;
        lastRevision = frame.revision;
        submitted = true;
    }
public:
    ULONGLONG lastConsumerBeatMs = 0;

    void spaceChange(const XrEventDataReferenceSpaceChangePending& change) {
        if (change.referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL) return;
        const auto at = std::upper_bound(spaceChanges.begin(), spaceChanges.end(), change.changeTime,
            [](XrTime time, const auto& event) { return time < event.changeTime; });
        spaceChanges.insert(at, change);
    }

    XrResult end(const XrFrameEndInfo* frame) {
        if (destroyed) return XR_ERROR_HANDLE_INVALID;
        if (!frame || frame->type != XR_TYPE_FRAME_END_INFO) return next.end(handle, frame);
        updateLocalOrigin(frame->displayTime);
        if (!frame->layerCount || !frame->layers || frame->layerCount >= maxLayers || unusable)
            return next.end(handle, frame);
        consumerBeacon.pulse(lastConsumerBeatMs, false);
        if (!reader.read(sro::OpenXR)) return next.end(handle, frame);
        try {
            if (!initialized) {
                if (!setup()) unusable = true;
                initialized = true;
            }
            if (!unusable) uploadFrame();
            if (!unusable && submitted) {
                XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
                quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                if (!locateQuad(frame->displayTime, displayed, quad)) return next.end(handle, frame);
                quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quad.subImage.swapchain = swapchain;
                quad.subImage.imageRect.extent = {sro::Size, sro::Size};
                quad.size = {displayed.widthMeters, displayed.widthMeters};
                layers.assign(frame->layers, frame->layers + frame->layerCount);
                layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad));
                XrFrameEndInfo extended = *frame;
                extended.layerCount = static_cast<uint32_t>(layers.size());
                extended.layers = layers.data();
                return next.end(handle, &extended);
            }
        } catch (...) {
            unusable = true;
        }
        return next.end(handle, frame);
    }

    void cleanup() {
        if (fence && lastFence && fence->GetCompletedValue() < lastFence
            && SUCCEEDED(fence->SetEventOnCompletion(lastFence, fenceEvent.get())))
            WaitForSingleObject(fenceEvent.get(), INFINITE);
        if (swapchain) next.destroySwapchain(swapchain);
        if (localSpace) next.destroySpace(localSpace);
        if (space) next.destroySpace(space);
        destroyed = true;
    }
};

std::mutex lock;
std::unordered_map<XrInstance, Instance> instances;
std::unordered_map<XrSession, std::shared_ptr<Session>> sessions;

std::shared_ptr<Session> FindSession(XrSession session) {
    const std::lock_guard guard(lock);
    const auto iter = sessions.find(session);
    return iter == sessions.end() ? nullptr : iter->second;
}

XrResult XRAPI_CALL EndFrame(XrSession session, const XrFrameEndInfo* frame) {
    const auto state = FindSession(session);
    if (!state) return XR_ERROR_HANDLE_INVALID;
    const std::lock_guard guard(state->guard);
    return state->end(frame);
}

XrResult XRAPI_CALL DestroySession(XrSession session) {
    const auto state = FindSession(session);
    if (!state) return XR_ERROR_HANDLE_INVALID;
    const std::lock_guard guard(state->guard);
    if (state->destroyed) return XR_ERROR_HANDLE_INVALID;
    state->cleanup();
    const auto result = state->next.destroy(session);
    bool anySupportedLeft = false;
    {
        const std::lock_guard registry(lock);
        sessions.erase(session);
        for (const auto& entry : sessions) {
            if (entry.second && entry.second->maxLayers > 0) {
                anySupportedLeft = true;
                break;
            }
        }
    }
    if (!anySupportedLeft) consumerBeacon.clear();
    return result;
}

XrResult XRAPI_CALL DestroyInstance(XrInstance instance) {
    std::vector<std::shared_ptr<Session>> owned;
    PFN_xrDestroyInstance destroy;
    {
        const std::lock_guard registry(lock);
        const auto found = instances.find(instance);
        if (found == instances.end()) return XR_ERROR_HANDLE_INVALID;
        destroy = found->second.destroy;
        for (const auto& entry : sessions) if (entry.second->owner == instance) owned.push_back(entry.second);
    }
    for (const auto& state : owned) DestroySession(state->handle);
    const auto result = destroy(instance);
    if (XR_SUCCEEDED(result)) {
        const std::lock_guard registry(lock);
        instances.erase(instance);
    }
    return result;
}

XrResult XRAPI_CALL CreateSession(XrInstance instance, const XrSessionCreateInfo* info, XrSession* session) {
    Instance api{};
    {
        const std::lock_guard guard(lock);
        const auto iter = instances.find(instance);
        if (iter == instances.end()) return XR_ERROR_HANDLE_INVALID;
        api = iter->second;
    }
    const auto result = api.createSession(instance, info, session);
    if (XR_FAILED(result)) return result;

    // Keep dispatch for every application session, even when its renderer is unsupported.
    const XrGraphicsBindingD3D11KHR* b11 = nullptr;
    const XrGraphicsBindingD3D12KHR* b12 = nullptr;
    for (auto* chain = static_cast<const XrBaseInStructure*>(info->next); chain; chain = chain->next) {
        if (chain->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR) b11 = reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(chain);
        if (chain->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) b12 = reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(chain);
    }
    const Dispatch next(api.get, instance);
    if (!next.end || !next.destroy) return result;
    try {
        const auto state = std::make_shared<Session>(*session, instance, next, b11, b12, b12 && api.pimaxQuadRefresh);
        if ((b11 || b12) && api.properties && next.canDraw()) {
            XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
            if (XR_SUCCEEDED(api.properties(instance, info->systemId, &properties))
                && properties.graphicsProperties.maxSwapchainImageWidth >= sro::Size
                && properties.graphicsProperties.maxSwapchainImageHeight >= sro::Size)
                state->maxLayers = properties.graphicsProperties.maxLayerCount;
        }
        if (state->maxLayers > 0) {
            consumerBeacon.pulse(state->lastConsumerBeatMs, true);
        }
        const std::lock_guard guard(lock);
        sessions.emplace(*session, state);
    } catch (...) {
        next.destroy(*session);
        *session = XR_NULL_HANDLE;
        return XR_ERROR_OUT_OF_MEMORY;
    }
    return result;
}

XrResult XRAPI_CALL PollEvent(XrInstance instance, XrEventDataBuffer* event) {
    PFN_xrPollEvent poll = nullptr;
    {
        const std::lock_guard guard(lock);
        const auto iter = instances.find(instance);
        if (iter == instances.end()) return XR_ERROR_HANDLE_INVALID;
        poll = iter->second.poll;
        if (!poll) return XR_ERROR_FUNCTION_UNSUPPORTED;
    }
    const auto result = poll(instance, event);
    if (result == XR_SUCCESS && event && event->type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        const auto& change = *reinterpret_cast<const XrEventDataReferenceSpaceChangePending*>(event);
        if (const auto state = FindSession(change.session)) {
            const std::lock_guard guard(state->guard);
            if (!state->destroyed) {
                try { state->spaceChange(change); }
                catch (...) { /* Event delivery to the game still succeeds. */ }
            }
        }
    }
    return result;
}

XrResult XRAPI_CALL GetProc(XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    if (!function || !name) return XR_ERROR_VALIDATION_FAILURE;
    *function = nullptr;
    if (!std::strcmp(name, "xrGetInstanceProcAddr")) {
        *function = reinterpret_cast<PFN_xrVoidFunction>(GetProc);
        return XR_SUCCESS;
    }
    PFN_xrGetInstanceProcAddr get;
    {
        const std::lock_guard guard(lock);
        const auto iter = instances.find(instance);
        if (iter == instances.end()) return XR_ERROR_HANDLE_INVALID;
        get = iter->second.get;
    }

    const auto result = get(instance, name, function);
    if (XR_FAILED(result) || !*function) return result;
    if (!std::strcmp(name, "xrCreateSession")) *function = reinterpret_cast<PFN_xrVoidFunction>(CreateSession);
    if (!std::strcmp(name, "xrDestroySession")) *function = reinterpret_cast<PFN_xrVoidFunction>(DestroySession);
    if (!std::strcmp(name, "xrDestroyInstance")) *function = reinterpret_cast<PFN_xrVoidFunction>(DestroyInstance);
    if (!std::strcmp(name, "xrEndFrame")) *function = reinterpret_cast<PFN_xrVoidFunction>(EndFrame);
    if (!std::strcmp(name, "xrPollEvent")) *function = reinterpret_cast<PFN_xrVoidFunction>(PollEvent);
    return result;
}

XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo* info, const XrApiLayerCreateInfo* layer, XrInstance* instance) {
    if (!layer || !layer->nextInfo || !layer->nextInfo->nextCreateApiLayerInstance || !layer->nextInfo->nextGetInstanceProcAddr)
        return XR_ERROR_INITIALIZATION_FAILED;
    auto get = layer->nextInfo->nextGetInstanceProcAddr;
    XrApiLayerCreateInfo forwarded = *layer;
    forwarded.nextInfo = layer->nextInfo->next;
    const auto result = layer->nextInfo->nextCreateApiLayerInstance(info, &forwarded, instance);
    if (XR_FAILED(result)) return result;
    Instance dispatch{get, Load<PFN_xrDestroyInstance>(get, *instance, "xrDestroyInstance"),
        Load<PFN_xrCreateSession>(get, *instance, "xrCreateSession"),
        Load<PFN_xrGetSystemProperties>(get, *instance, "xrGetSystemProperties"),
        Load<PFN_xrPollEvent>(get, *instance, "xrPollEvent")};
    const auto instanceProperties = Load<PFN_xrGetInstanceProperties>(get, *instance, "xrGetInstanceProperties");
    XrInstanceProperties runtime{XR_TYPE_INSTANCE_PROPERTIES};
    if (instanceProperties && XR_SUCCEEDED(instanceProperties(*instance, &runtime))) {
        dispatch.pimaxQuadRefresh = std::strcmp(runtime.runtimeName, "Pimax OpenXR") == 0;
    }
    if (!dispatch.destroy || !dispatch.createSession) {
        if (dispatch.destroy) dispatch.destroy(*instance);
        *instance = XR_NULL_HANDLE;
        return XR_ERROR_INITIALIZATION_FAILED;
    }
    try {
        const std::lock_guard guard(lock);
        instances.emplace(*instance, dispatch);
    } catch (...) {
        dispatch.destroy(*instance);
        *instance = XR_NULL_HANDLE;
        return XR_ERROR_OUT_OF_MEMORY;
    }
    return result;
}
}

extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderApiLayerInterface(
    const XrNegotiateLoaderInfo* loader, const char* name, XrNegotiateApiLayerRequest* layer) {
    if (!loader || !name || !layer || std::strcmp(name, "XR_APILAYER_CORMOR_simracing_overlay")
        || loader->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO
        || loader->structVersion != XR_LOADER_INFO_STRUCT_VERSION || loader->structSize < sizeof(*loader)
        || layer->structType != XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST
        || layer->structVersion != XR_API_LAYER_INFO_STRUCT_VERSION || layer->structSize < sizeof(*layer)
        || loader->minInterfaceVersion > XR_CURRENT_LOADER_API_LAYER_VERSION
        || loader->maxInterfaceVersion < XR_CURRENT_LOADER_API_LAYER_VERSION
        || XR_VERSION_MAJOR(loader->maxApiVersion) != 1) return XR_ERROR_INITIALIZATION_FAILED;
    layer->layerInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
    layer->layerApiVersion = std::min(loader->maxApiVersion, XR_CURRENT_API_VERSION);
    if (layer->layerApiVersion < loader->minApiVersion) return XR_ERROR_INITIALIZATION_FAILED;
    layer->getInstanceProcAddr = GetProc;
    layer->createApiLayerInstance = CreateInstance;
    return XR_SUCCESS;
}
