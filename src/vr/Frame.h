#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "Pose.h"

namespace sro {
constexpr wchar_t FrameMapping[] = L"Local\\SimRacingOverlay.VR.Frame.v2";
constexpr wchar_t FrameMutex[] = L"Local\\SimRacingOverlay.VR.Lock.v2";
constexpr wchar_t OpenXrConsumerMapping[] = L"Local\\SimRacingOverlay.OpenXR.Consumer.v1";
constexpr wchar_t OpenXrWakeEvent[] = L"Local\\SimRacingOverlay.OpenXR.DemandEvent.v1";
constexpr uint64_t ConsumerLeaseMs = 2500;
constexpr uint32_t Signature = 0x32524f53; // SOR2
constexpr uint32_t Size = 640;
constexpr uint32_t RowBytes = Size * 4;
constexpr uint32_t PixelBytes = RowBytes * Size;
constexpr uint64_t LeaseMs = 1800;
constexpr uint32_t OpenXR = 1;
constexpr uint32_t SteamVR = 2;
constexpr uint32_t Head = 0;
constexpr uint32_t Fixed = 1;

struct ConsumerState {
    volatile LONG64 lastActiveMs;
    volatile LONG64 reserved;
};
static_assert(sizeof(ConsumerState) == 16);

struct Header {
    uint32_t signature;
    uint32_t mode;
    uint32_t bytes;
    float widthMeters;
    float xMeters;
    float yMeters;
    float distanceMeters;
    uint32_t lease;
    Rotation rotation;
    uint32_t tracking;
    uint32_t anchorRequest;
};
static_assert(sizeof(Header) == 56 && offsetof(Header, lease) == 28
    && offsetof(Header, rotation) == 32 && offsetof(Header, tracking) == 48
    && offsetof(Header, anchorRequest) == 52);

inline bool Valid(const Header& frame) {
    return frame.signature == Signature && (frame.mode == OpenXR || frame.mode == SteamVR)
        && (frame.bytes == 0 || frame.bytes == PixelBytes)
        && std::isfinite(frame.widthMeters) && frame.widthMeters > 0
        && Finite({frame.xMeters, frame.yMeters, frame.distanceMeters})
        && UnitRotation(frame.rotation) && (frame.tracking == Head || frame.tracking == Fixed)
        && frame.anchorRequest != 0 && (frame.lease == 0 || (frame.lease == 1 && frame.bytes == 0));
}

inline Pose RelativePose(const Header& header) {
    // A quad behind the user faces toward the captured head pose by default.
    const auto q = header.distanceMeters < 0
        ? Multiply(Rotation{0, 1, 0, 0}, header.rotation) : header.rotation;
    return {q, {header.xMeters, header.yMeters, -header.distanceMeters}};
}

struct Frame {
    ULONGLONG heartbeat;
    uint64_t revision;
    Header header;
    std::array<uint8_t, PixelBytes> pixels;
};

class Handle {
    HANDLE handle = nullptr;
public:
    explicit Handle(HANDLE value = nullptr) : handle(value) {}
    ~Handle() { if (*this) CloseHandle(handle); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return handle && handle != INVALID_HANDLE_VALUE; }
    HANDLE get() const { return handle; }
    void reset(HANDLE value = nullptr) {
        if (*this) CloseHandle(handle);
        handle = value;
    }
};

class Lock {
    HANDLE handle;
    bool locked;
public:
    explicit Lock(HANDLE mutex) : handle(mutex), locked(false) {
        if (!handle) return;
        const DWORD state = WaitForSingleObject(handle, 0);
        locked = state == WAIT_OBJECT_0 || state == WAIT_ABANDONED;
    }
    ~Lock() { if (locked) ReleaseMutex(handle); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    explicit operator bool() const { return locked; }
};

// Consumer never waits for the desktop process. The last good frame can be kept
// between publications, and its lease expires when the source disappears.
class Reader {
    Handle mapping;
    Handle mutex;
    const Frame* shared = nullptr;
    ULONGLONG retryAt = 0;
public:
    Frame local{};
    ~Reader() { if (shared) UnmapViewOfFile(shared); }
    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    bool read(uint32_t mode) {
        const auto now = GetTickCount64();
        if (!shared && now >= retryAt) {
            retryAt = now + 500;
            mutex.reset(OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, FrameMutex));
            mapping.reset(OpenFileMappingW(FILE_MAP_READ, FALSE, FrameMapping));
            if (mutex && mapping)
                shared = static_cast<const Frame*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof(Frame)));
        }
        if (!shared) return false;
        const Lock lock(mutex.get());
        if (lock) {
            local.heartbeat = shared->heartbeat;
            local.header = shared->header;
            if (local.revision != shared->revision) {
                local.revision = shared->revision;
                if (Valid(local.header) && local.header.bytes == PixelBytes)
                    local.pixels = shared->pixels;
            }
        }
        return local.heartbeat && GetTickCount64() - local.heartbeat < LeaseMs
            && Valid(local.header) && local.header.mode == mode && local.header.bytes == PixelBytes;
    }
};

inline void StoreBgra(uint8_t* dst, const uint8_t* src, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i) {
        dst[4 * i] = src[4 * i + 2];
        dst[4 * i + 1] = src[4 * i + 1];
        dst[4 * i + 2] = src[4 * i];
        dst[4 * i + 3] = src[4 * i + 3];
    }
}
}
