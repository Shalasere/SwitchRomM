#include "romm/queue_store.hpp"

#include "romm/filesystem.hpp"
#include "romm/json.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace romm {

namespace {

bool shouldPersistState(QueueState s) {
    return s == QueueState::Pending || s == QueueState::Downloading || s == QueueState::Finalizing ||
           s == QueueState::Resumable;
}

std::string queueToJson(const std::vector<QueueItem>& items) {
    json::Builder b;
    json::Node root = b.object();
    root.set("version", 1);
    json::Node list = b.array();
    for (const auto& q : items) {
        json::Node game = b.object();
        game.set("id", q.game.id)
            .set("title", q.game.title)
            .set("platform_id", q.game.platformId)
            .set("platform_slug", q.game.platformSlug)
            .set("fs_name", q.game.fsName)
            .set("file_id", q.game.fileId)
            .set("cover_url", q.game.coverUrl)
            .set("download_url", q.game.downloadUrl)
            .set("size_bytes", q.game.sizeBytes);
        json::Node files = b.array();
        for (const auto& f : q.bundle.files) {
            json::Node file = b.object();
            file.set("file_id", f.fileId)
                .set("name", f.name)
                .set("url", f.url)
                .set("size_bytes", f.sizeBytes)
                .set("relative_path", f.relativePath)
                .set("category", f.category);
            files.push(file);
        }
        json::Node bundle = b.object();
        bundle.set("rom_id", q.bundle.romId)
            .set("title", q.bundle.title)
            .set("platform_slug", q.bundle.platformSlug)
            .set("mode", q.bundle.mode)
            .set("files", files);
        json::Node item = b.object();
        item.set("game", game).set("bundle", bundle);
        list.push(item);
    }
    root.set("items", list);
    return b.write(root);
}

void parseFileSpec(json::Value o, DownloadFileSpec& f) {
    f.fileId = o["file_id"].text();
    f.name = o["name"].text();
    f.url = o["url"].text();
    f.sizeBytes = o["size_bytes"].unsignedOr0();
    f.relativePath = o["relative_path"].text();
    f.category = o["category"].text();
}

void parseBundle(json::Value o, DownloadBundle& b) {
    b.romId = o["rom_id"].text();
    b.title = o["title"].text();
    b.platformSlug = o["platform_slug"].text();
    b.mode = o["mode"].text();
    for (json::Value v : o["files"].items()) {
        if (!v.isObject()) {
            continue;
        }
        DownloadFileSpec f{};
        parseFileSpec(v, f);
        if (!f.url.empty() && !f.name.empty() && f.sizeBytes > 0) {
            b.files.push_back(std::move(f));
        }
    }
}

void parseGame(json::Value o, Game& g) {
    g.id = o["id"].text();
    g.title = o["title"].text();
    g.platformId = o["platform_id"].text();
    g.platformSlug = o["platform_slug"].text();
    g.fsName = o["fs_name"].text();
    g.fileId = o["file_id"].text();
    g.coverUrl = o["cover_url"].text();
    g.downloadUrl = o["download_url"].text();
    g.sizeBytes = o["size_bytes"].unsignedOr0();
}

// The same ROM: compared by RomM ROM id, or by file id when an entry has no ROM id. Never by
// file name: different games often share one (EBOOT.PBP, game.iso).
bool sameIdentity(const QueueItem& a, const QueueItem& b) {
    if (!a.game.id.empty() && !b.game.id.empty()) {
        return a.game.id == b.game.id;
    }
    return !a.game.fileId.empty() && !b.game.fileId.empty() && a.game.fileId == b.game.fileId;
}

bool hasIdentityMatch(const std::vector<QueueItem>& list, const QueueItem& item) {
    return std::any_of(list.begin(), list.end(),
                       [&](const QueueItem& existing) { return sameIdentity(existing, item); });
}

bool hasTerminalHistoryMatch(const std::vector<QueueItem>& history, const QueueItem& item) {
    return std::any_of(history.begin(), history.end(), [&](const QueueItem& existing) {
        if (!sameIdentity(existing, item)) {
            return false;
        }
        return existing.state == QueueState::Completed || existing.state == QueueState::Cancelled;
    });
}

} // namespace

bool saveQueueState(const std::vector<QueueItem>& queue, std::string& outError, const std::string& path) {
    outError.clear();
    // The UI thread and the download worker both save; one write at a time.
    static std::mutex saveMutex;
    std::lock_guard<std::mutex> saveLock(saveMutex);

    std::vector<QueueItem> snapshot;
    snapshot.reserve(queue.size());
    for (const auto& q : queue) {
        if (shouldPersistState(q.state)) {
            snapshot.push_back(q);
        }
    }

    std::error_code ec;
    const std::filesystem::path statePath(path);
    if (snapshot.empty()) {
        std::filesystem::remove(statePath, ec); // best effort clear stale queue snapshot
        std::filesystem::remove(path + ".tmp", ec);
        return true;
    }

    std::filesystem::path parent = statePath.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            outError = "Failed to create queue state dir: " + parent.string() + " err=" + ec.message();
            return false;
        }
    }

    // Write a complete temp file, then swap it in. Horizon's rename will not replace an existing
    // file, so the old snapshot is removed first; loadQueueState falls back to the temp file if
    // the app stops between the two steps.
    const std::string payload = queueToJson(snapshot);
    const std::string tmpPath = path + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            outError = "Failed to open queue state file for write: " + tmpPath;
            return false;
        }
        out << payload;
        out.flush();
        if (!out.good()) {
            outError = "Failed writing queue state file: " + tmpPath;
            return false;
        }
    }
    std::filesystem::remove(statePath, ec);
    ec.clear();
    std::filesystem::rename(tmpPath, statePath, ec);
    if (ec) {
        outError = "Failed to replace queue state file: " + path + " err=" + ec.message();
        return false;
    }
    return true;
}

bool loadQueueState(const Config& cfg, std::vector<QueueItem>& queue, const std::vector<QueueItem>& history,
                    std::string& outError, const std::string& path) {
    outError.clear();

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        // A save may have stopped after removing the old snapshot but before renaming the new one.
        in.open(path + ".tmp", std::ios::binary);
    }
    if (!in) {
        return true; // no snapshot yet
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.empty()) {
        return true;
    }

    json::Document doc;
    if (!doc.parse(text) || !doc.root().isObject()) {
        outError = "Invalid queue state JSON.";
        return false;
    }
    const json::Value items = doc.root()["items"];
    if (!items.isArray()) {
        outError = "Queue state missing items array.";
        return false;
    }

    std::vector<QueueItem> recovered;
    for (json::Value v : items.items()) {
        if (!v.isObject()) {
            continue;
        }
        QueueItem qi{};
        qi.state = QueueState::Pending;
        if (v["game"].isObject()) {
            parseGame(v["game"], qi.game);
        }
        if (v["bundle"].isObject()) {
            parseBundle(v["bundle"], qi.bundle);
        }

        if (qi.bundle.romId.empty()) {
            qi.bundle.romId = qi.game.id;
        }
        if (qi.bundle.title.empty()) {
            qi.bundle.title = qi.game.title;
        }
        if (qi.bundle.platformSlug.empty()) {
            qi.bundle.platformSlug = qi.game.platformSlug;
        }

        // Fallback for legacy/minimal snapshot entries.
        if (qi.bundle.files.empty() && !qi.game.downloadUrl.empty() && !qi.game.fileId.empty() &&
            !qi.game.fsName.empty() && qi.game.sizeBytes > 0) {
            DownloadFileSpec f{};
            f.fileId = qi.game.fileId;
            f.name = qi.game.fsName;
            f.url = qi.game.downloadUrl;
            f.sizeBytes = qi.game.sizeBytes;
            qi.bundle.files.push_back(std::move(f));
        }

        if (qi.game.id.empty() || qi.bundle.files.empty()) {
            continue;
        }
        recovered.push_back(std::move(qi));
    }

    if (recovered.empty()) {
        return true;
    }

    for (auto& qi : recovered) {
        if (isGameCompletedOnDisk(qi.game, cfg) || hasIdentityMatch(queue, qi) ||
            hasTerminalHistoryMatch(history, qi)) {
            continue;
        }
        queue.push_back(std::move(qi));
    }
    return true;
}

} // namespace romm
