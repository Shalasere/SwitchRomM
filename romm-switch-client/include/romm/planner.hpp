#pragma once

#include "romm/models.hpp"
#include "romm/platform_prefs.hpp"
#include <vector>

namespace romm {

struct DownloadFileSpec {
    std::string fileId;
    std::string name;
    std::string url;
    uint64_t sizeBytes{0};
    std::string relativePath; // optional subpath within bundle output
    std::string category;     // e.g., game/dlc/update
};

struct DownloadBundle {
    std::string romId;
    std::string title;
    std::string platformSlug;
    std::string mode; // single_best | bundle_best | all_files (for future use)
    std::vector<DownloadFileSpec> files;

    uint64_t totalSize() const {
        uint64_t sum = 0;
        for (const auto& f : files) {
            sum += f.sizeBytes;
        }
        return sum;
    }
};

// Which of the ROM's files to download, by the platform's rules: one best file, a bundle (every
// disc plus its playlist, say) or all files. Only files of the "game" category are considered.
// A non-empty `modeOverride` (the Settings screen's "Files to download") replaces every platform's mode.
DownloadBundle buildBundleFromGame(const Game& g, const PlatformPrefs& prefs, const std::string& modeOverride = "");

} // namespace romm
