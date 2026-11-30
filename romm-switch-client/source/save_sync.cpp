#include "romm/save_sync.hpp"

#include "romm/json.hpp"
#include "romm/util.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace romm {

namespace {

std::string extensionOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return std::string();
    }
    return util::toLowerAscii(path.substr(dot));
}

std::string stemOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

// Days from 1970-01-01 to a civil date (Howard Hinnant's algorithm).
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

} // namespace

SyncAction decideSync(const std::optional<LocalSave>& local, const std::optional<ServerSave>& server,
                      const std::optional<SyncRecord>& record) {
    if (!local && !server) {
        return SyncAction::Nothing;
    }
    if (local && !server) {
        return SyncAction::Upload;
    }
    if (!local && server) {
        return SyncAction::Download;
    }
    if (local->md5 == server->md5) {
        return SyncAction::InSync;
    }
    if (!record) {
        return SyncAction::Conflict; // never synced, and the two differ: only the user knows which is right
    }
    const bool localChanged = local->md5 != record->localMd5;
    const bool serverChanged = server->md5 != record->serverMd5;
    if (localChanged && !serverChanged) {
        return SyncAction::Upload;
    }
    if (serverChanged && !localChanged) {
        return SyncAction::Download;
    }
    return SyncAction::Conflict; // both changed (or neither, yet they differ: the record is stale)
}

ConflictPolicy conflictPolicyFromString(const std::string& value) {
    if (value == "newest") {
        return ConflictPolicy::Newest;
    }
    if (value == "server") {
        return ConflictPolicy::Server;
    }
    if (value == "console") {
        return ConflictPolicy::Console;
    }
    return ConflictPolicy::Ask;
}

const char* conflictPolicyName(ConflictPolicy policy) {
    switch (policy) {
        case ConflictPolicy::Newest:
            return "newest";
        case ConflictPolicy::Server:
            return "server";
        case ConflictPolicy::Console:
            return "console";
        case ConflictPolicy::Ask:
            break;
    }
    return "ask";
}

SyncAction resolveConflict(ConflictPolicy policy, const LocalSave& local, const ServerSave& server) {
    switch (policy) {
        case ConflictPolicy::Server:
            return SyncAction::Download;
        case ConflictPolicy::Console:
            return SyncAction::Upload;
        case ConflictPolicy::Newest: {
            const auto serverTime = parseIsoTime(server.updatedAt);
            const int64_t gap = serverTime ? local.modifiedAt - *serverTime : 0;
            if (!serverTime || local.modifiedAt <= 0 || (gap < kNewestMarginSeconds && gap > -kNewestMarginSeconds)) {
                return SyncAction::Conflict;
            }
            return local.modifiedAt > *serverTime ? SyncAction::Upload : SyncAction::Download;
        }
        case ConflictPolicy::Ask:
            break;
    }
    return SyncAction::Conflict;
}

std::optional<int64_t> parseIsoTime(const std::string& text) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6 ||
        month < 1 || month > 12 || day < 1 || day > 31) {
        return std::nullopt;
    }
    int64_t seconds = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 +
                      hour * 3600 + minute * 60 + second;
    // An offset such as +02:00 after the seconds (and any fraction); Z or none means UTC.
    const size_t timePart = text.find('T');
    const size_t sign = text.find_first_of("+-", timePart == std::string::npos ? 0 : timePart);
    if (sign != std::string::npos) {
        int offH = 0, offM = 0;
        if (std::sscanf(text.c_str() + sign + 1, "%2d:%2d", &offH, &offM) >= 1) {
            const int64_t offset = offH * 3600 + offM * 60;
            seconds -= text[sign] == '+' ? offset : -offset;
        }
    }
    return seconds;
}

std::string saveStemFor(const std::vector<std::pair<std::string, uint64_t>>& files) {
    for (const char* preferred : {".m3u", ".cue", ".gdi"}) {
        std::vector<std::string> sheets;
        for (const auto& [path, size] : files) {
            (void)size;
            if (extensionOf(path) == preferred) {
                sheets.push_back(path);
            }
        }
        if (sheets.size() == 1) {
            return stemOf(sheets.front());
        }
        if (sheets.size() > 1) {
            return std::string(); // which one RetroArch loads is not known
        }
    }
    if (files.empty()) {
        return std::string();
    }
    const auto largest =
        std::max_element(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    return stemOf(largest->first);
}

RetroArchSaveLayout readRetroArchSaveLayout(const std::string& cfgText) {
    RetroArchSaveLayout layout;
    bool sortByCore = true;
    bool sortByContent = false;
    std::istringstream in(cfgText);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = util::trimmed(line.substr(0, eq));
        std::string value = util::trimmed(line.substr(eq + 1));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
            value = value.substr(1, value.size() - 2);
        }
        if (key == "savefile_directory") {
            // "default" (or empty) keeps RetroArch's own default; a path starting with "/" is on the SD
            // card. Anything else (such as "~/...") is not understood, and the default is kept.
            if (!value.empty() && value.front() == '/') {
                layout.saveDir = "sdmc:" + value;
            } else if (value.rfind("sdmc:/", 0) == 0) {
                layout.saveDir = value;
            }
            while (layout.saveDir.size() > 6 && layout.saveDir.back() == '/') {
                layout.saveDir.pop_back();
            }
        } else if (key == "sort_savefiles_enable") {
            sortByCore = value == "true";
        } else if (key == "sort_savefiles_by_content_enable") {
            sortByContent = value == "true";
        }
    }
    layout.sortedByCore = sortByCore || sortByContent;
    return layout;
}

bool loadSyncState(const std::string& path, SyncState& out, std::string& err) {
    out = SyncState{};
    std::error_code ec;
    std::string readPath = path;
    if (!std::filesystem::exists(path, ec)) {
        // A save may have stopped after removing the old file but before renaming the new one.
        readPath = path + ".tmp";
        if (!std::filesystem::exists(readPath, ec)) {
            return true; // nothing synced yet
        }
    }
    std::ifstream in(readPath, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    json::Document doc;
    if (!doc.parse(text, &err) || !doc.root().isObject()) {
        err = "save_sync.json is unreadable (" + err + "); fix or delete it";
        return false;
    }
    out.serverUrl = doc.root()["server_url"].stringOr();
    for (auto [romId, entry] : doc.root()["roms"].members()) {
        SyncRecord record;
        record.localMd5 = entry["local_md5"].stringOr();
        record.serverMd5 = entry["server_md5"].stringOr();
        record.serverId = entry["server_id"].text();
        out.byRomId[romId] = record;
    }
    return true;
}

bool saveSyncState(const std::string& path, const SyncState& state, std::string& err) {
    json::Builder b;
    json::Node root = b.object();
    root.set("version", 1).set("server_url", state.serverUrl);
    json::Node roms = b.object();
    for (const auto& [romId, record] : state.byRomId) {
        json::Node entry = b.object();
        entry.set("local_md5", record.localMd5).set("server_md5", record.serverMd5).set("server_id", record.serverId);
        roms.set(romId.c_str(), entry);
    }
    root.set("roms", roms);
    // Write beside the old file and swap it in; Horizon's rename does not replace a file.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << b.write(root, true) << "\n";
        if (!out.good()) {
            err = "Could not write " + tmp;
            return false;
        }
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        err = "Could not replace " + path + ": " + ec.message();
        return false;
    }
    return true;
}

} // namespace romm
