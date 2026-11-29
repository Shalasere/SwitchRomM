#pragma once

#include "romm/models.hpp"
#include "romm/errors.hpp"
#include "romm/platform_prefs.hpp"
#include "romm/planner.hpp"
#include <atomic>
#include <string>
#include <vector>
#include <mutex>
#include <utility>

namespace romm {

enum class QueueState { Pending, Downloading, Finalizing, Completed, Resumable, Failed, Cancelled };
enum class RomFilter { All, Queued, Resumable, Failed, Completed, NotQueued };
enum class RomSort { TitleAsc, TitleDesc, SizeDesc, SizeAsc };
enum class WorkerEventType { DownloadFailureState, DownloadCompletion };

struct QueueItem {
    Game game;
    DownloadBundle bundle;
    QueueState state{QueueState::Pending};
    std::string error;

    QueueItem() = default;

    QueueItem(const Game& g, QueueState s, const std::string& errStr = std::string())
        : game(g), state(s), error(errStr) {}
};

struct WorkerEvent {
    WorkerEventType type{WorkerEventType::DownloadFailureState};
    bool failed{false};
    std::string message;
};

struct Status {
    // TODO(thread-safety): use this mutex (or an event queue) to guard shared state between UI and worker.
    mutable std::mutex mutex;

    bool validHost{false};
    bool validCredentials{false};

    // Current UI/view state
    enum class View {
        PLATFORMS,
        ROMS,
        DETAIL,
        QUEUE,
        ERROR,
        DOWNLOADING,
        DIAGNOSTICS,
        UPDATER,
        ACCOUNT
    } currentView{View::PLATFORMS};

    // Data loaded from API
    std::vector<Platform> platforms;
    std::vector<Game> roms;    // active (filtered/sorted) list used by UI
    std::vector<Game> romsAll; // master list fetched from server for indexing
    uint64_t romsRevision{0};  // bump when `roms` changes to let UI caches avoid O(N) per-frame rebuilds
    uint64_t romsAllRevision{0};
    std::string romSearchQuery;
    RomFilter romFilter{RomFilter::All};
    RomSort romSort{RomSort::TitleAsc};
    uint64_t romListOptionsRevision{0};
    PlatformPrefs platformPrefs;

    // Selection indices for views
    int selectedPlatformIndex{0};
    int selectedRomIndex{0};
    int selectedQueueIndex{0};
    bool queueReorderActive{false}; // when true in QUEUE: D-pad reorders the selected item instead of moving cursor
    // Selected platform identity (used to keep UI and behavior correlated even if indices drift).
    std::string currentPlatformId;
    std::string currentPlatformSlug;
    std::string currentPlatformName;
    std::vector<View> navStack;                // simple stack for PLATFORMS -> ROMS -> DETAIL navigation
    View prevQueueView{View::ROMS};            // where to return when leaving queue
    View prevDiagnosticsView{View::PLATFORMS}; // where to return when leaving diagnostics
    View prevUpdaterView{View::PLATFORMS};     // where to return when leaving updater

    // Download queue and progress
    std::vector<QueueItem> downloadQueue;
    std::vector<QueueItem> downloadHistory; // completed/failed items for UI display
    uint64_t downloadQueueRevision{0};      // bump when queue contents or states change
    uint64_t downloadHistoryRevision{0};    // bump when history changes
    std::atomic<size_t> currentDownloadIndex{0};
    std::atomic<size_t> currentDownloadFileCount{0};
    std::atomic<uint64_t> currentDownloadSize{0};
    std::atomic<uint64_t> currentDownloadedBytes{0};
    std::atomic<uint64_t> totalDownloadBytes{0};
    std::atomic<uint64_t> totalDownloadedBytes{0};
    std::string currentDownloadTitle;
    double lastSpeedMBps{0.0}; // last measured throughput in MB/s, updated by worker
    std::atomic<bool> downloadWorkerRunning{false};
    std::atomic<bool> lastDownloadFailed{false};
    std::string lastDownloadError;
    bool downloadCompleted{false};
    bool burnInMode{false}; // burn-in prevention "black screen" overlay for DOWNLOADING

    // Async flags (unused/legacy)
    std::atomic<bool> platformsReady{false};
    std::atomic<bool> romsReady{false};
    std::atomic<bool> downloadInProgress{false};

    // Network/IO busy indicator for UI throbber.
    std::atomic<bool> netBusy{false};
    std::atomic<uint32_t> netBusySinceMs{0};
    std::string netBusyWhat;
    uint64_t romFetchGeneration{0}; // increments to cancel/ignore stale ROM fetches

    std::string lastError;
    ErrorInfo lastErrorInfo{};

    // Worker -> UI event channel for UI-facing status fields.
    std::vector<WorkerEvent> workerEvents;
    uint64_t workerEventsRevision{0};

    // Diagnostics probe state.
    bool diagnosticsServerReachableKnown{false};
    bool diagnosticsServerReachable{false};
    bool diagnosticsProbeInFlight{false};
    uint64_t diagnosticsProbeGeneration{0};
    uint32_t diagnosticsLastProbeMs{0};
    std::string diagnosticsLastProbeDetail;

    // Updater state (GitHub latest release check + staged .nro download)
    bool updateCheckInFlight{false};
    bool updateChecked{false};
    bool updateAvailable{false};
    std::string updateLatestTag;
    std::string updateLatestName;
    std::string updateLatestPublishedAt;
    std::string updateReleaseHtmlUrl;
    std::string updateAssetName;
    std::string updateAssetUrl;
    uint64_t updateAssetSizeBytes{0};
    std::string updateAssetSha256;
    bool updateDownloadInFlight{false};
    bool updateDownloaded{false};
    std::string updateStagedPath;
    std::string updateStatus;
    std::string updateError;
};

// Labels shown in the ROM list header and written to the log.
inline const char* romFilterLabel(RomFilter filter) {
    switch (filter) {
        case RomFilter::All:
            return "All";
        case RomFilter::Queued:
            return "Queued";
        case RomFilter::Resumable:
            return "Resumable";
        case RomFilter::Failed:
            return "Failed";
        case RomFilter::Completed:
            return "Completed";
        case RomFilter::NotQueued:
            return "NotQueued";
    }
    return "All";
}

inline const char* romSortLabel(RomSort sort) {
    switch (sort) {
        case RomSort::TitleAsc:
            return "Title A-Z";
        case RomSort::TitleDesc:
            return "Title Z-A";
        case RomSort::SizeDesc:
            return "Size High-Low";
        case RomSort::SizeAsc:
            return "Size Low-High";
    }
    return "Title A-Z";
}

// Helper to run a callable while holding the status mutex, returning its result.
// Keeps locking policy consistent across UI and worker paths.
template <typename F>
auto withStatusLock(Status& st, F&& fn) -> decltype(fn()) {
    std::lock_guard<std::mutex> lock(st.mutex);
    return fn();
}

inline void postWorkerEvent(Status& st, WorkerEvent ev) {
    std::lock_guard<std::mutex> lock(st.mutex);
    st.workerEvents.push_back(std::move(ev));
    st.workerEventsRevision++;
}

} // namespace romm
