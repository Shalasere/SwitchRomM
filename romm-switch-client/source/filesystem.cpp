#include "romm/filesystem.hpp"
#include "romm/paths.hpp"
#include "romm/logger.hpp"
#include "romm/util.hpp"
#include <cstdio>
#include <filesystem>
#include <sys/statvfs.h>

namespace romm {

bool ensureDirectory(const std::string& path) {
    std::filesystem::path p(path);
    std::error_code ec;
    bool ok = std::filesystem::create_directories(p, ec) || std::filesystem::exists(p, ec);
    if (!ok) {
        logError("Failed to ensure directory: " + path);
    }
    return ok;
}

bool fileExists(const std::string& path) {
    std::filesystem::path p(path);
    std::error_code ec;
    return std::filesystem::exists(p, ec);
}

uint64_t getFreeSpace(const std::string& path) {
    struct statvfs s{};
    if (statvfs(path.c_str(), &s) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(s.f_bavail) * static_cast<uint64_t>(s.f_frsize);
}

std::string safePathComponent(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c >= 32 && c < 127 && c != '/' && c != '\\' && c != ':') {
            out.push_back(static_cast<char>(c));
        }
    }
    // "." and ".." (or any all-dot name) would point at the current or parent folder once joined
    // into a path, so a server-supplied id or slug could escape the download directory.
    if (out.find_first_not_of('.') == std::string::npos) {
        out = "rom";
    }
    return out;
}

std::string romFolderName(const Game& g) {
    // Matches the names already written by earlier releases (safePathComponent never returns empty).
    return safePathComponent(g.title) + "_" + safePathComponent(!g.id.empty() ? g.id : g.fileId);
}

static std::string platformComponent(const Game& g) {
    return safePathComponent(g.platformSlug.empty() ? "unknown" : g.platformSlug);
}

std::string romFinalDir(const Config& cfg, const Game& g) {
    return cfg.downloadDir + "/" + platformComponent(g) + "/" + romFolderName(g);
}

std::string romTempDir(const Config& cfg, const Game& g) {
    return cfg.downloadDir + "/temp/" + platformComponent(g) + "/" + safePathComponent(!g.id.empty() ? g.id : g.fileId);
}

static std::string inProgressMarker(const Config& cfg, const Game& g) {
    return romTempDir(cfg, g) + "/in_progress";
}

void markDownloadInProgress(const Config& cfg, const Game& g) {
    if (!ensureDirectory(romTempDir(cfg, g))) {
        return;
    }
    if (std::FILE* f = std::fopen(inProgressMarker(cfg, g).c_str(), "wb")) {
        std::fputs(g.title.c_str(), f);
        std::fclose(f);
    }
}

void clearDownloadInProgress(const Config& cfg, const Game& g) {
    std::error_code ec;
    std::filesystem::remove(inProgressMarker(cfg, g), ec);
    const std::filesystem::path romTemp = romTempDir(cfg, g);
    if (std::filesystem::is_empty(romTemp, ec) && !ec) {
        std::filesystem::remove(romTemp, ec);
        const auto platformTemp = romTemp.parent_path();
        if (std::filesystem::is_empty(platformTemp, ec) && !ec) {
            std::filesystem::remove(platformTemp, ec);
        }
    }
}

bool isGameCompletedOnDisk(const Game& g, const Config& cfg) {
    std::error_code ec;
    // Anything left in the ROM's temp area (in-progress marker, partial parts, a failure
    // manifest) means the download is not finished, even if some files reached their folder.
    const std::filesystem::path romTemp = romTempDir(cfg, g);
    if (std::filesystem::exists(romTemp, ec) && !std::filesystem::is_empty(romTemp, ec)) {
        return false;
    }

    // Current layout: <downloadDir>/<platform>/<Title>_<romId>/... (or a single file of that name).
    const std::filesystem::path finalDir = romFinalDir(cfg, g);
    if (std::filesystem::is_regular_file(finalDir, ec)) {
        return true;
    }
    if (std::filesystem::is_directory(finalDir, ec) && !std::filesystem::is_empty(finalDir, ec)) {
        return true;
    }

    // Backward compatibility: flat layout under <downloadDir>/<platform>/ and <downloadDir>/.
    const std::string idSafe = safePathComponent(!g.id.empty() ? g.id : g.fileId);
    const std::string plat = platformComponent(g);
    for (const char* ext : {".xci", ".nsp"}) {
        for (const auto& p : {std::filesystem::path(cfg.downloadDir) / plat / (idSafe + ext),
                              std::filesystem::path(cfg.downloadDir) / (idSafe + ext)}) {
            if (std::filesystem::is_regular_file(p, ec)) {
                return true;
            }
        }
    }
    return false;
}

int migrateAppData(const std::string& fromDir, const std::string& toDir, const std::string& oldestPrefsPath) {
    static const char* const kFiles[] = {".env",
                                         "config.json",
                                         "auth.json",
                                         "auth.json.bak",
                                         "queue_state.json",
                                         "queue_state.json.tmp",
                                         "update_pending.txt",
                                         "platform_prefs.json",
                                         "log.txt",
                                         "log.txt.1"};
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<std::pair<fs::path, fs::path>> moves;
    for (const char* name : kFiles) {
        moves.emplace_back(fs::path(fromDir) / name, fs::path(toDir) / name);
    }
    moves.emplace_back(fs::path(fromDir) / "app_update", fs::path(toDir) / "app_update");
    if (!oldestPrefsPath.empty()) {
        moves.emplace_back(oldestPrefsPath, fs::path(toDir) / "platform_prefs.json");
    }
    int moved = 0;
    for (const auto& [from, to] : moves) {
        if (!fs::exists(from, ec) || fs::exists(to, ec)) {
            continue; // nothing to move, or the new location already has its own copy
        }
        fs::create_directories(to.parent_path(), ec);
        ec.clear();
        fs::rename(from, to, ec);
        if (!ec) {
            ++moved;
        }
    }
    return moved;
}

} // namespace romm
