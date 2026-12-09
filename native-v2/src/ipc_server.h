#pragma once
#include "json.h"
#include "win_sync.h"
#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace sro {

class LocalIpcServer {
public:
    using LayoutSaveFn = std::function<Json(const Json& layout)>;
    using VrFrameFn = std::function<bool(int epoch, const uint8_t* pixels, size_t len)>;
    using MgrIpcFn = std::function<Json(const Json& req)>;
    using TestDiagFn = std::function<Json(const std::string& query)>;

    LocalIpcServer() = default;
    ~LocalIpcServer();

    bool start(int bridgePort, const std::string& hudToken, const std::string& mgrToken, bool testMode,
               LayoutSaveFn onSaveLayout, VrFrameFn onVrFrame, MgrIpcFn onMgrIpc, TestDiagFn onTestDiag = nullptr);
    void stop();

    int port() const { return state_ ? state_->port : 0; }
    std::string hudToken() const { return state_ ? state_->hudToken : std::string(); }
    std::string mgrToken() const { return state_ ? state_->mgrToken : std::string(); }

private:
    struct State {
        uintptr_t listenSock = ~static_cast<uintptr_t>(0);
        int port = 0;
        int bridgePort = 18764;
        std::string hudToken;
        std::string mgrToken;
        bool testMode = false;
        std::atomic<bool> running{false};
        std::atomic<int> activeClients{0};
        WinLock clientsMu;
        std::set<uintptr_t> activeSocks;
        LayoutSaveFn onSaveLayout;
        VrFrameFn onVrFrame;
        MgrIpcFn onMgrIpc;
        TestDiagFn onTestDiag;
    };

    static void acceptLoop(std::shared_ptr<State> st);
    static void handleClient(const std::shared_ptr<State>& st, uintptr_t sock);

    std::shared_ptr<State> state_;
    HANDLE threadHandle_ = nullptr;
    bool wsaStarted_ = false;
};

}  // namespace sro
