#pragma once
#include "json.h"
#include "win_sync.h"
#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace sro {

// ============================================================================
// 1. WheelStore (exact port of wheel-store.js)
// ============================================================================
class WheelStore {
public:
    struct Entry {
        std::string id;
        std::string name;
        std::string url;
        std::string sha256;
        std::string source = "official";
    };

    bool init(const std::wstring& appRoot, const std::wstring& dataRoot);
    Json list() const;
    Json downloadAndInstall(const std::string& id);  // blocking, call on worker thread
    Json importLocal(const Json& data, const std::string& source = "local");
    bool isInstalled(const std::string& id) const;

    static bool ValidateWheelPack(const Json& data, std::string& err);
    static bool ValidateWheelPngBase64(const std::string& dataUrl, std::string& err);

private:
    std::vector<Entry> readLocalEntries() const;
    bool findEntry(const std::string& id, Entry& out) const;
    bool verifyPackBytes(const std::vector<uint8_t>& bytes, const Entry& item, std::string& err) const;

    struct InstallCacheEntry {
        uint64_t size = 0;
        uint64_t mtime = 0;
        std::string expectedSha;
        bool valid = false;
    };

    std::wstring dataRoot_;
    std::wstring packsDir_;
    std::map<std::string, Entry> catalog_;
    std::vector<std::string> catalogOrder_;
    mutable WinLock inflightMu_;
    std::map<std::string, bool> inflight_;
    mutable std::map<std::string, InstallCacheEntry> installCache_;
};

// ============================================================================
// 2. ComponentHost (exact port of component-host.js)
// ============================================================================
class ComponentHost {
public:
    void init(const std::wstring& dataRoot);
    Json readSnapshot(std::string& err) const;
    std::vector<Json> readPackages(const Json& snapshot, std::string& err) const;
    static bool InspectPackage(const Json& input, std::string& err);
    Json stageActivate(const Json& pack, const std::string& source,
                       const std::function<Json(const Json& selection, const std::vector<Json>& packs)>& validateSelection,
                       std::string& err);
    Json restoreBaseline(std::string& err);
    bool restoreSnapshot(const Json& previous, const std::string& expectedRevision, std::string& err);
    bool writeSelection(const Json& currentSnapshot, const Json& validatedSelection, Json& outNext, std::string& err);

private:
    std::wstring dataRoot_;
    std::wstring activeFile() const;
};

// ============================================================================
// 3. UpdateService (exact port of desktop-updates.js + lixing-update.cjs)
// ============================================================================
class UpdateService {
public:
    using StateCb = std::function<void(const Json& state)>;

    UpdateService();
    ~UpdateService();

    void init(HMODULE selfMod, int certResId, const std::wstring& appRoot,
              const std::wstring& dataRoot, const std::string& currentVersion,
              ComponentHost* compHost, WheelStore* wheelStore, StateCb onState);
    void dispose();

    Json snapshot() const;
    Json check(bool force);                   // worker thread
    Json download(const std::string& kind);   // worker thread
    Json inspectLocal(const std::wstring& filePath);
    Json applyPending(const std::function<bool()>& beforeApply,
                      const std::function<bool(const std::string& expectedRev, std::string& err)>& reloadHud,
                      const std::function<Json(const Json& sel, const std::vector<Json>& packs)>& validateCompSel);
    Json clearModules(const std::function<bool()>& beforeApply,
                      const std::function<bool(const std::string& expectedRev, std::string& err)>& reloadHud);
    Json install(const std::function<bool()>& beforeApply,
                 const std::function<void()>& requestExitForUpdate);
    std::string releaseUrl() const;

    static int CompareVersion(const std::string& a, const std::string& b);
    static bool IsValidVersion(const std::string& v);

private:
    friend struct UpdateOpGuard;
    struct ArtifactSpec {
        std::string kind;
        std::string hotfixKind;
        std::string name;
        std::string url;
        std::string sha256;
        size_t size = 0;
        std::string baseVersion;
        std::string moduleVersion;
    };

    struct PendingItem {
        bool active = false;
        std::string kind;    // "setup", "hotfix", "components", "wheel"
        std::string source;  // "official", "local"
        std::string version;
        Json data;
        std::vector<uint8_t> rawBytes;
        std::wstring setupFile;
        ArtifactSpec spec;
    };

    struct Impl {
        mutable WinLock mu_;
        std::atomic<bool> disposed_{false};
        std::atomic<bool> busy_{false};
        int activeOps_ = 0;
        HANDLE idleEv_ = nullptr;
        HANDLE stopEv_ = nullptr;
        std::wstring appRoot_;
        std::wstring dataRoot_;
        std::string currentVersion_;
        std::vector<uint8_t> certDer_;
        ComponentHost* compHost_ = nullptr;
        WheelStore* wheelStore_ = nullptr;
        StateCb onState_;

        Json state_ = Json::object();
        double lastCheckAt_ = -1e18;

        bool hasTrusted_ = false;
        std::string trustedVersion_;
        std::vector<uint8_t> trustedManifestBytes_;
        std::vector<uint8_t> trustedSigBytes_;
        std::map<std::string, ArtifactSpec> trustedArtifacts_;  // "setup", "hotfix"

        PendingItem pending_;
        PendingItem stagedSetup_;

        Impl();
        ~Impl();
    };

    static bool VerifyManifestSignature(const Impl& impl,
                                        const std::vector<uint8_t>& manifestBytes,
                                        const std::vector<uint8_t>& sigBytes,
                                        const std::string& targetVersion,
                                        Json& outManifest,
                                        std::string& err);
    static bool RecordTrust(const Impl& impl,
                            const std::string& targetVersion,
                            const std::vector<uint8_t>& manifestBytes,
                            std::string& err);
    static Json ReadActiveModules(const Impl& impl);
    static Json ComponentStateJson(const Impl& impl);
    static Json SnapshotLocked(const Impl& impl);
    static Json MakeErrWithSelf(const std::shared_ptr<Impl>& self, const char* msg);
    static void TakePublishLocked(const Impl& impl, Json& outSnap, StateCb& outCb);
    static void PublishState(const Json& snap, const StateCb& cb);

    std::shared_ptr<Impl> impl_;
};

// ============================================================================
// 4. VrManager (exact port of desktop-vr.js)
// ============================================================================
class VrManager {
public:
    using ChangedCb = std::function<void()>;

    void init(const std::wstring& appRoot, ChangedCb onChanged, HANDLE jobObject = nullptr, bool testMode = false);
    void dispose();

    static Json NormalizeVr(const Json& input);
    static bool ValidVrPlacement(const Json& input);

    void configure(const Json& value);
    bool reanchor();
    bool registerOpenXr(bool enabled, std::string& err);
    bool submitFrame(int epoch, const uint8_t* pixels, size_t len);
    void pause();
    int demandEpoch() const;  // -1 when no demand
    bool isConsumerActive() const;
    Json stateJson() const;
    bool isInstalled() const;

private:
    void launchLocked();
    void syncStableOpenXrLocked();
    void cleanupStaleOpenXrRegistry();
    void stopChildLocked(bool switching, HANDLE& outProc, HANDLE& outStdoutTh, HANDLE& outStdin);
    void joinAndCloseChild(HANDLE hProc, HANDLE hStdoutTh, HANDLE hStdin);
    void stdoutReaderLoop(HANDLE hRead, uint64_t gen);
    void writerLoop();

    mutable WinLock mu_;
    std::wstring appRoot_;
    std::wstring openXrStableDir_;
    std::wstring manifestPath_;
    std::wstring openXrDllPath_;
    HANDLE jobObject_ = nullptr;
    bool testMode_ = false;
    ChangedCb onChanged_;

    Json wanted_ = Json::object();
    std::string activeMode_;
    std::string phase_ = "off";
    int key_ = 1;
    uint32_t anchorRequest_ = 1;
    bool disposed_ = false;
    bool closing_ = false;
    bool reconcileNeeded_ = false;
    bool consumerActive_ = false;

    HANDLE hProcess_ = nullptr;
    HANDLE hStdinWrite_ = nullptr;
    HANDLE stdoutThread_ = nullptr;
    uint64_t childGen_ = 0;
    uint64_t retryAtMs_ = 0;
    bool hasLastHeader_ = false;
    uint8_t lastHeader_[56]{};
    // Single-slot latest-frame buffer consumed asynchronously by writerThread_
    bool pendingSend_ = false;
    bool pendingHasPixels_ = false;
    uint64_t pendingGen_ = 0;
    int pendingEpoch_ = 0;
    uint8_t pendingHeader_[56]{};
    std::vector<uint8_t> pendingPixels_;
    HANDLE writerThread_ = nullptr;
    HANDLE frameEv_ = nullptr;
    HANDLE stopWriterEv_ = nullptr;
};

// ============================================================================
// 5. Fh6Manager (exact port of fh6-capture.js + desktop-main.js relay/handoff)
// ============================================================================
class Fh6Manager {
public:
    using SaveSettingsFn = std::function<bool(const std::string& key, const Json& val)>;
    using PublishCaptureFn = std::function<void(const Json& state)>;
    using PublishHandoffFn = std::function<void(const Json& result)>;

    void init(const std::wstring& appRoot, const std::wstring& dataRoot, int bridgePort,
              SaveSettingsFn saveFn, PublishCaptureFn onCapture, PublishHandoffFn onHandoff);
    void dispose();
    void restoreFromSettings(const Json& desktopSettings);

    Json getRelayState(const Json& desktopSettings);
    Json getCaptureState() const;
    Json configureRelay(const Json& desktopSettings, const Json& input);
    Json configureCapture(const Json& desktopSettings, const Json& input);

    static Json ConfiguredRelay(const Json& desktopSettings);
    static Json NormalizeCapture(const Json& value);

private:
    Json getCaptureStateLocked() const;
    Json readCurrentDesktopSettings(const Json& fallback) const;
    void stopCaptureLocked(HANDLE& outOldThread);
    void stopHandoffThreadLocked(HANDLE& outOldThread);
    void joinOrRetireThread(HANDLE hThread);
    void reapRetiringThreads(bool waitAll);
    bool cancelActiveHandoffOpLocked();
    void startCaptureAuthorize();
    void watchRelayHandoff(int handoffId, int listenPort, int forwardPort);
    void watchCaptureHandoff(int handoffId);
    bool finishHandoff(int handoffId, const std::string& error, bool quiet = false);
    bool finishHandoffOpLocked(int handoffId, const std::string& error, bool quiet = false);

    WinLock opMu_;
    mutable WinLock mu_;
    std::wstring appRoot_;
    std::wstring dataRoot_;
    int bridgePort_ = 18764;
    SaveSettingsFn saveFn_;
    PublishCaptureFn onCapture_;
    PublishHandoffFn onHandoff_;

    std::atomic<bool> disposed_{false};
    Json captureCfg_ = Json::object();
    std::string capturePhase_ = "disabled";
    std::string captureError_;
    HANDLE hPipe_ = INVALID_HANDLE_VALUE;
    HANDLE stopCaptureEv_ = nullptr;
    int captureSerial_ = 0;
    uint64_t captureSessionGen_ = 0;
    HANDLE captureThread_ = nullptr;

    // Handoff state
    int handoffId_ = 0;
    bool handoffActive_ = false;
    std::string handoffMode_;
    std::string handoffOther_;
    Json handoffPrevious_ = Json::object();
    Json cachedRelay_ = Json::object();
    HANDLE handoffThread_ = nullptr;
    HANDLE stopHandoffEv_ = nullptr;
    std::vector<HANDLE> retiringThreads_;
};

}  // namespace sro
