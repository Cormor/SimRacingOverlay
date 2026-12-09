#pragma once
#include <windows.h>
#include <functional>

namespace sro {

// Zero-CRT-bloat Win32 synchronization primitives (replaces std::mutex / std::thread
// to avoid pulling ~350 KB of static ConcRT / libcpmt into /MT single-file executable).
class WinLock {
    SRWLOCK srw_ = SRWLOCK_INIT;
public:
    WinLock() = default;
    WinLock(const WinLock&) = delete;
    WinLock& operator=(const WinLock&) = delete;
    void lock() noexcept { AcquireSRWLockExclusive(&srw_); }
    void unlock() noexcept { ReleaseSRWLockExclusive(&srw_); }
};

class WinGuard {
    WinLock& lk_;
public:
    explicit WinGuard(WinLock& lk) noexcept : lk_(lk) { lk_.lock(); }
    ~WinGuard() noexcept { lk_.unlock(); }
    WinGuard(const WinGuard&) = delete;
    WinGuard& operator=(const WinGuard&) = delete;
};

struct WinThreadFnBox {
    std::function<void()> fn;
};

inline DWORD WINAPI WinThreadEntry(LPVOID param) {
    auto* box = static_cast<WinThreadFnBox*>(param);
    if (box) {
        auto fn = std::move(box->fn);
        delete box;
        if (fn) fn();
    }
    return 0;
}

inline HANDLE StartWinThread(std::function<void()> fn) {
    auto* box = new WinThreadFnBox{std::move(fn)};
    HANDLE h = CreateThread(nullptr, 0, WinThreadEntry, box, 0, nullptr);
    if (!h) delete box;
    return h;
}

inline bool SpawnDetachedThread(std::function<void()> fn) {
    HANDLE h = StartWinThread(std::move(fn));
    if (!h) return false;
    CloseHandle(h);
    return true;
}

}  // namespace sro
