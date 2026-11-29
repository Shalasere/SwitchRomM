#include "romm/download_storage.hpp"

#include "romm/downloader.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/status.hpp"

#ifdef __SWITCH__
#include <switch.h>
#include <switch/runtime/devices/fs_dev.h> // fsdevSetConcatenationFileAttribute
#endif
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>

namespace romm {

namespace {

// Room kept free beyond what a download needs, so the SD card never fills completely.
constexpr uint64_t kFreeSpaceMarginBytes = 200ULL * 1024ULL * 1024ULL;

bool hasPartSuffix(const std::string& name) {
    return name.size() > 5 && name.substr(name.size() - 5) == ".part";
}

bool queryFreeSpace(const std::string& path, uint64_t& outFreeBytes) {
    struct statvfs vfs{};
    if (statvfs(path.c_str(), &vfs) != 0) {
        return false;
    }
    outFreeBytes = static_cast<uint64_t>(vfs.f_bavail) * static_cast<uint64_t>(vfs.f_frsize);
    return true;
}

bool parsePartIndex(const std::string& name, int& outIdx) {
    if (name.size() <= 5 || name.substr(name.size() - 5) != ".part") {
        return false;
    }
    std::string stem = name.substr(0, name.size() - 5);
    if (stem.empty()) {
        return false;
    }
    for (char c : stem) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    outIdx = std::atoi(stem.c_str());
    return true;
}

} // namespace

uint64_t partSizeFor(const Config& cfg, uint64_t totalSize) {
    return cfg.fat32Safe ? kDbiPartSizeBytes : totalSize;
}

Manifest buildManifestFor(const Game& g, uint64_t totalSize, uint64_t partSize) {
    Manifest m;
    m.rommId = g.id;
    m.fileId = g.fileId;
    m.fsName = g.fsName.empty() ? safePathComponent(g.title) : g.fsName;
    m.title = g.title;
    m.url = g.downloadUrl;
    m.totalSize = totalSize;
    m.partSize = partSize == 0 ? totalSize : partSize;
    partSize = m.partSize;
    uint64_t remaining = totalSize;
    int idx = 0;
    while (remaining > 0) {
        uint64_t sz = (remaining > partSize) ? partSize : remaining;
        m.parts.push_back(ManifestPart{idx, sz, ""});
        remaining -= sz;
        idx++;
    }
    return m;
}

bool writeManifestFile(const std::string& path, const Manifest& m) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out << manifestToJson(m);
    return true;
}

bool readManifestFile(const std::string& path, Manifest& m) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string err;
    return manifestFromJson(content, m, err);
}

bool ensureFreeSpace(const std::string& path, uint64_t neededBytes, uint64_t* outFreeBytes) {
    uint64_t freeBytes = 0;
    if (!queryFreeSpace(path, freeBytes)) {
        return true; // best effort
    }
    if (outFreeBytes) {
        *outFreeBytes = freeBytes;
    }
    return freeBytes >= neededBytes + kFreeSpaceMarginBytes;
}

// Best-effort recursive directory delete used for cleaning stale temp folders.
void removeDirRecursive(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return;
    }
    std::filesystem::remove_all(path, ec);
    if (ec) {
        logLine("Warning: failed to remove dir " + path + " err=" + ec.message());
    } else {
        logLine("Removed dir " + path);
    }
}

// Remove empty parent directories up to (but not including) stopDir.
void removeEmptyParents(std::filesystem::path p, const std::filesystem::path& stopDir) {
    std::error_code ec;
    while (p != stopDir && p.has_parent_path()) {
        if (!std::filesystem::exists(p, ec)) {
            break;
        }
        if (!std::filesystem::is_empty(p, ec)) {
            break;
        }
        std::filesystem::remove(p, ec);
        if (ec) {
            break;
        }
        p = p.parent_path();
    }
}

uint64_t outputSizeOnDisk(const std::filesystem::path& path) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(path, ec)) {
        const auto size = std::filesystem::file_size(path, ec);
        return ec ? 0 : static_cast<uint64_t>(size);
    }
    if (!std::filesystem::is_directory(path, ec)) {
        return 0;
    }
    uint64_t total = 0;
    for (std::filesystem::directory_iterator it(path, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        std::error_code fileEc;
        if (name.size() != 2 || !std::isdigit(static_cast<unsigned char>(name[0])) ||
            !std::isdigit(static_cast<unsigned char>(name[1])) || !it->is_regular_file(fileEc)) {
            continue;
        }
        const auto size = it->file_size(fileEc);
        if (!fileEc) {
            total += static_cast<uint64_t>(size);
        }
    }
    return ec ? 0 : total;
}

std::string partFilePath(const std::string& tmpDir, int index) {
    return tmpDir + "/" + (index < 10 ? "0" : "") + std::to_string(index) + ".part";
}

std::vector<std::pair<int, uint64_t>> scanPartFiles(const std::string& tmpDir) {
    std::vector<std::pair<int, uint64_t>> parts;
    DIR* d = opendir(tmpDir.c_str());
    if (!d) {
        return parts;
    }
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        int idx = -1;
        if (!parsePartIndex(ent->d_name, idx)) {
            continue;
        }
        std::string p = tmpDir + "/" + ent->d_name;
        struct stat st{};
        if (stat(p.c_str(), &st) == 0) {
            parts.push_back({idx, static_cast<uint64_t>(st.st_size)});
        }
    }
    closedir(d);
    return parts;
}

uint64_t partBytesOnDisk(const std::string& tmpDir) {
    uint64_t total = 0;
    DIR* d = opendir(tmpDir.c_str());
    if (!d) {
        return 0;
    }
    struct dirent* ent;
    while ((ent = readdir(d)) != nullptr) {
        std::string n = ent->d_name;
        if (hasPartSuffix(n)) {
            std::string p = tmpDir + "/" + n;
            struct stat st{};
            if (stat(p.c_str(), &st) == 0) {
                total += static_cast<uint64_t>(st.st_size);
            }
        }
    }
    closedir(d);
    return total;
}

bool finalizeParts(const std::string& tmpDir, const std::string& finalDir) {
    // Drop manifest (avoid carrying metadata into the final folder).
    std::error_code rmManifestEc;
    std::filesystem::remove(tmpDir + "/manifest.json", rmManifestEc);
    // rename *.part -> 00/01... and move dir + set archive bit
    DIR* d = opendir(tmpDir.c_str());
    if (!d) {
        return false;
    }
    struct dirent* ent;
    std::vector<std::string> partFiles;
    while ((ent = readdir(d)) != nullptr) {
        std::string n = ent->d_name;
        if (n.size() > 5 && n.substr(n.size() - 5) == ".part") {
            partFiles.push_back(n);
        }
    }
    closedir(d);
    std::sort(partFiles.begin(), partFiles.end());

    // If only one part and it fits in a single file, emit a plain XCI/NSP file instead of a folder.
    if (partFiles.size() == 1) {
        std::string src = tmpDir + "/" + partFiles[0];
        struct stat st{};
        uint64_t sz = 0;
        if (stat(src.c_str(), &st) == 0) {
            sz = static_cast<uint64_t>(st.st_size);
        }
        char magicBuf[8] = {};
        std::ifstream mf(src, std::ios::binary);
        mf.read(magicBuf, sizeof(magicBuf));
        std::ostringstream magicHex;
        for (int i = 0; i < (int)mf.gcount(); ++i) {
            if (i) {
                magicHex << " ";
            }
            magicHex << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
                     << (static_cast<int>(static_cast<unsigned char>(magicBuf[i])) & 0xFF);
        }
        logLine("Finalize single-part: " + src + " size=" + std::to_string(sz) + " magic=" + magicHex.str());
        mf.close(); // ensure handle closed before we move the file
        // best-effort remove any stale file
        std::error_code rmEc;
        std::filesystem::remove(finalDir, rmEc);
        if (rmEc) {
            logLine("Warning: could not remove existing " + finalDir + " err=" + rmEc.message());
        }
        std::error_code renEc;
        std::filesystem::rename(src, finalDir, renEc);
        if (renEc) {
            logLine("Failed to move single part " + src + " -> " + finalDir + " err=" + renEc.message() +
                    " errno=" + std::to_string(errno) + " strerror=" + std::string(strerror(errno)));
            // fallback: copy then remove source
            std::error_code cpEc;
            std::filesystem::copy_file(src, finalDir, std::filesystem::copy_options::overwrite_existing, cpEc);
            if (cpEc) {
                logLine("Copy fallback failed " + src + " -> " + finalDir + " err=" + cpEc.message());
                return false;
            }
            std::error_code delEc;
            std::filesystem::remove(src, delEc);
            if (delEc) {
                logLine("Warning: failed to remove source after copy " + src + " err=" + delEc.message());
            }
        }
        // remove now-empty temp dir
        removeDirRecursive(tmpDir);
        logLine("Finalize complete (single part) for " + finalDir);
        return true;
    }

    logLine("Finalize multi-part: parts=" + std::to_string(partFiles.size()) + " dst=" + finalDir);
    for (auto& f : partFiles) {
        std::string src = tmpDir + "/" + f;
        std::string dst = tmpDir + "/" + f.substr(0, f.size() - 5); // strip .part
        if (rename(src.c_str(), dst.c_str()) != 0) {
            logLine("Failed to rename part " + src + " -> " + dst + " errno=" + std::to_string(errno));
            return false;
        }
    }
    // If a previous finalDir exists (stale/failed), clear it before moving new data in.
    removeDirRecursive(finalDir);
    if (rename(tmpDir.c_str(), finalDir.c_str()) != 0) {
        logLine("Failed to move " + tmpDir + " -> " + finalDir);
        return false;
    }
    // Best-effort: set concatenation (archive) attribute so DBI treats this as a packaged title folder.
#ifdef __SWITCH__
    Result rc = fsdevSetConcatenationFileAttribute(finalDir.c_str());
    if (R_FAILED(rc)) {
        logLine("Warning: failed to set concatenation/archive bit on " + finalDir + " rc=" + std::to_string(rc));
    }
#endif
    logLine("Finalize complete for " + finalDir);
    return true;
}

std::string sanitizeRelativePath(const std::string& rel) {
    // Split on separators, drop "." and "..", collapse empties, clamp segment length.
    std::vector<std::string> segments;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) {
            return;
        }
        if (cur == "." || cur == "..") {
            cur.clear();
            return;
        }
        if (cur.size() > 80) {
            cur = cur.substr(0, 80);
        }
        segments.push_back(cur);
        cur.clear();
    };
    for (char c : rel) {
        if (c == '/' || c == '\\') {
            flush();
        } else if (c >= 32 && c < 127 && c != ':') {
            cur.push_back(c);
        }
    }
    flush();
    std::string out;
    for (size_t i = 0; i < segments.size(); ++i) {
        if (i) {
            out.push_back('/');
        }
        out += segments[i];
    }
    return out;
}

DownloadBundle singleFileBundle(const Game& g) {
    DownloadBundle b;
    b.romId = g.id;
    b.title = g.title;
    b.platformSlug = g.platformSlug;
    DownloadFileSpec f;
    f.fileId = g.fileId;
    f.name = g.fsName.empty() ? g.title : g.fsName;
    f.url = g.downloadUrl;
    f.sizeBytes = g.sizeBytes;
    b.files.push_back(std::move(f));
    return b;
}

bool loadLocalManifests(Status& status, const Config& cfg, std::string& outError) {
    namespace fs = std::filesystem;
    outError.clear();
    const fs::path tempRoot = fs::path(cfg.downloadDir) / "temp";
    // The build uses -fno-exceptions, so only the error_code overloads are safe here:
    // a throwing overload would abort the app on any SD error during startup.
    std::error_code scanEc;
    if (!fs::exists(tempRoot, scanEc)) {
        return true; // nothing to load
    }

    struct Found {
        Manifest manifest;
        fs::path dirPath;
        std::string platformSlug;
    };

    std::vector<Found> manifests;
    fs::recursive_directory_iterator scan(tempRoot, fs::directory_options::skip_permission_denied, scanEc);
    for (; !scanEc && scan != fs::recursive_directory_iterator(); scan.increment(scanEc)) {
        const fs::directory_entry& entry = *scan;
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc)) {
            continue;
        }
        if (entry.path().filename() != "manifest.json") {
            continue;
        }
        Manifest m;
        if (!readManifestFile(entry.path().string(), m)) {
            continue;
        }
        fs::path parent = entry.path().parent_path();
        // temp/<platform>/<rom>/<file>/... -> extract platform slug as first element after tempRoot
        std::string platSlug = "unknown";
        fs::path rel;
        std::error_code ec;
        rel = fs::relative(parent, tempRoot, ec);
        if (!ec && rel.has_parent_path()) {
            auto it = rel.begin();
            if (it != rel.end()) {
                platSlug = it->string();
            }
        }
        manifests.push_back({m, parent, platSlug});
    }
    if (scanEc) {
        logLine("Temp scan stopped early (" + scanEc.message() + "); some resumable downloads may be missing.");
    }

    std::lock_guard<std::mutex> lock(status.mutex);
    for (const auto& found : manifests) {
        const Manifest& m = found.manifest;
        auto alreadyQ =
            std::find_if(status.downloadQueue.begin(), status.downloadQueue.end(), [&](const QueueItem& qi) {
                if (!m.rommId.empty()) {
                    if (qi.game.id != m.rommId) {
                        return false;
                    }
                } else if (qi.game.fsName != m.fsName) {
                    return false;
                }
                if (!m.fileId.empty()) {
                    return qi.game.fileId == m.fileId;
                }
                return true;
            });
        if (alreadyQ != status.downloadQueue.end()) {
            continue;
        }
        auto already =
            std::find_if(status.downloadHistory.begin(), status.downloadHistory.end(), [&](const QueueItem& qi) {
                if (!m.rommId.empty()) {
                    if (qi.game.id != m.rommId) {
                        return false;
                    }
                } else if (qi.game.fsName != m.fsName) {
                    return false;
                }
                if (!m.fileId.empty()) {
                    return qi.game.fileId == m.fileId;
                }
                return true;
            });
        if (already != status.downloadHistory.end()) {
            continue;
        }
        QueueItem qi;
        qi.game.id = m.rommId;
        qi.game.fileId = m.fileId;
        qi.game.fsName = m.fsName;
        qi.game.title = m.title.empty() ? m.fsName : m.title;
        qi.game.downloadUrl = m.url;
        qi.game.sizeBytes = m.totalSize;
        qi.game.platformSlug = found.platformSlug;
        qi.bundle = singleFileBundle(qi.game);
        qi.state = QueueState::Resumable;
        qi.error = "Resume available";
        bool allDone = !m.parts.empty() &&
                       std::all_of(m.parts.begin(), m.parts.end(), [](const ManifestPart& p) { return p.completed; });
        if (allDone) {
            qi.state = QueueState::Completed;
            qi.error.clear();
        }
        if (!m.failureReason.empty()) {
            qi.state = QueueState::Failed;
            qi.error = m.failureReason;
        }
        status.downloadHistory.push_back(qi);
    }
    if (!manifests.empty()) {
        status.downloadHistoryRevision++;
    }
    return true;
}

} // namespace romm
