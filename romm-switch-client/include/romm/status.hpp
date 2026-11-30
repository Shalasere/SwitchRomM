#pragma once

#include "romm/models.hpp"
#include "romm/errors.hpp"
#include "romm/platform_prefs.hpp"
#include "romm/planner.hpp"
#include "romm/save_sync_job.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace romm {

enum class RomFilter { All, Queued, Resumable, Failed, Completed, NotQueued };
enum class RomSort { TitleAsc, TitleDesc, SizeDesc, SizeAsc };

// A save conflict shown for the user to settle (save sync's "ask" rule).
struct SaveConflictPrompt {
    SaveSyncTarget rom;
    std::string consoleLine; // size and time of each side
    std::string serverLine;
    std::string serverId; // the two saves shown, so a choice is not applied to newer ones
    std::string localMd5;
};

// The UI's state: the current view, what was loaded from the server, selections, and the state
// of the diagnostics and updater screens. Only the UI thread touches it: background jobs return
// their results for the UI thread to apply, and downloads live in DownloadManager. So it has no lock.
struct Status {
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
        ACCOUNT,
        SETTINGS,
        SAVE_SYNC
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
    std::string queuePickedId;      // the ROM picked up for reordering, followed by id as the queue shifts
    // Selected platform identity (used to keep UI and behavior correlated even if indices drift).
    std::string currentPlatformId;
    std::string currentPlatformSlug;
    std::string currentPlatformName;
    View prevQueueView{View::ROMS};            // where to return when leaving queue
    View prevDiagnosticsView{View::PLATFORMS}; // where to return when leaving diagnostics
    View prevUpdaterView{View::PLATFORMS};     // where to return when leaving updater
    View prevSettingsView{View::PLATFORMS};    // where to return when leaving settings
    View prevSaveSyncView{View::PLATFORMS};    // where to return when leaving the save sync screen

    // Save sync screen: what the last run did, and a conflict waiting for the user's choice.
    bool saveSyncInFlight{false};
    std::vector<std::string> saveSyncLines;
    std::optional<SaveConflictPrompt> saveSyncConflict;
    int saveSyncChoice{0}; // 0 keeps the console's save, 1 keeps RomM's
    int selectedSettingIndex{0};
    std::string settingsMessage; // the result of the last change (saved, or why not)

    // Launched from the album or another applet, which leaves homebrew far less memory.
    bool appletMode{false};
    bool burnInMode{false}; // burn-in prevention "black screen" overlay for DOWNLOADING

    // Network/IO busy indicator for UI throbber.
    bool netBusy{false};
    uint32_t netBusySinceMs{0};
    std::string netBusyWhat;
    uint64_t romFetchGeneration{0}; // increments to cancel/ignore stale ROM fetches

    std::string lastError;
    ErrorInfo lastErrorInfo{};

    // Diagnostics probe state.
    bool diagnosticsServerReachableKnown{false};
    bool diagnosticsServerReachable{false};
    bool diagnosticsProbeInFlight{false};
    uint64_t diagnosticsProbeGeneration{0};
    std::string diagnosticsLastProbeDetail;

    // Updater state (GitHub latest release check + staged .nro download)
    bool updateCheckInFlight{false};
    bool updateChecked{false};
    bool updateAvailable{false};
    std::string updateLatestTag;
    std::string updateLatestName;
    std::string updateLatestPublishedAt;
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

// The header's busy spinner, shown while `what` is loading.
inline void setNetBusy(Status& status, const char* what, uint32_t nowMs) {
    status.netBusy = true;
    status.netBusySinceMs = nowMs;
    status.netBusyWhat = what;
}

inline void clearNetBusy(Status& status) {
    status.netBusy = false;
    status.netBusyWhat.clear();
}

} // namespace romm
