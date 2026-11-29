#pragma once

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/job_manager.hpp"
#include "romm/update.hpp"

#include <cstdint>
#include <string>

// The self-updater screen: check GitHub for a newer release, download its .nro next to the
// download cache, and leave a pointer so the next launch installs it (see self_update.hpp).
namespace romm {

struct App;

// Written after a verified download; read at startup by applyPendingSelfUpdate.
constexpr const char* kUpdatePendingPath = "sdmc:/switch/romm_switch_client/update_pending.txt";
constexpr const char* kUpdateLatestReleaseUrl = "https://api.github.com/repos/Shalasere/SwitchRomM/releases/latest";
constexpr const char* kUpdateAssetName = "romm-switch-client.nro";

struct UpdateCheckRequest {
    Config config;
    uint64_t generation{0};
};

struct UpdateCheckResult {
    uint64_t generation{0};
    bool ok{false};
    GitHubRelease release;
    GitHubAsset asset;
    bool updateAvailable{false};
    std::string error;
    ErrorInfo errorInfo{};
};

struct UpdateDownloadRequest {
    Config config;
    uint64_t generation{0};
    std::string url;
    std::string outPath;
    uint64_t expectedSizeBytes{0};
    std::string expectedSha256; // lowercase hex; empty when the release publishes no digest
    std::string version;        // release tag
};

struct UpdateDownloadResult {
    uint64_t generation{0};
    bool ok{false};
    std::string outPath;
    uint64_t bytes{0};
    std::string error;
    ErrorInfo errorInfo{};
};

struct Updater {
    LatestJobWorker<UpdateCheckRequest, UpdateCheckResult> checkJobs;
    LatestJobWorker<UpdateDownloadRequest, UpdateDownloadResult> downloadJobs;
    // One counter numbers both kinds of request; each kind remembers its latest so stale results
    // are ignored.
    uint64_t generation{0};
    uint64_t latestCheck{0};
    uint64_t latestDownload{0};
};

// Lowercase hex SHA-256 of a file on the SD card, or empty if it cannot be read.
std::string sha256OfFile(const std::string& path);

void startUpdaterWorkers(Updater& updater);
void stopUpdaterWorkers(Updater& updater);

// Show the prompt the UPDATER screen starts with.
void initializeUpdaterStatus(App& app);
// After the config loads: if an update was already downloaded, say so instead.
void loadStagedUpdateState(App& app);

void requestUpdateCheck(App& app);
void requestUpdateDownload(App& app);
void pollUpdater(App& app);

} // namespace romm
