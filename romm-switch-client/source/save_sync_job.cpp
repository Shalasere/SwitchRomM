#include "romm/save_sync_job.hpp"

#include "romm/filesystem.hpp"
#include "romm/logger.hpp"
#include "romm/paths.hpp"
#include "romm/save_api.hpp"
#include "romm/save_files.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace romm {

namespace fs = std::filesystem;

namespace {

using Kind = SaveSyncOutcome::Kind;

RetroArchSaveLayout saveLayout(const Config& cfg, const std::string& retroarchConfigPath) {
    std::ifstream in(retroarchConfigPath, std::ios::binary);
    const std::string text =
        in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string();
    RetroArchSaveLayout layout = readRetroArchSaveLayout(text);
    if (!cfg.retroarchSavesDir.empty()) {
        layout.saveDir = cfg.retroarchSavesDir;
    }
    return layout;
}

std::string extensionOf(const std::string& name) {
    const std::string ext = fs::path(name).extension().string();
    return ext == ".sav" || ext == ".srm" ? ext : std::string(".srm");
}

SaveSyncOutcome outcome(Kind kind, const SaveSyncTarget& rom, const std::string& detail = std::string()) {
    SaveSyncOutcome out;
    out.kind = kind;
    out.rom = rom;
    out.detail = detail;
    return out;
}

class SyncRun {
public:
    SyncRun(const SaveSyncRequest& request)
        : req_(request), layout_(saveLayout(request.config, request.retroarchConfigPath)) {
        if (!loadSyncState(req_.statePath, state_, stateError_)) {
            // Writing a fresh record would discard every other game's; stop instead.
            logWarn("Save sync: " + stateError_);
            return;
        }
        stateError_.clear();
        if (state_.serverUrl != req_.config.serverUrl) {
            // ROM ids are only unique per server: another server's records say nothing here.
            if (!state_.byRomId.empty()) {
                logLine("Save sync: records were for another server; starting over for " + req_.config.serverUrl);
            }
            state_ = SyncState{};
            state_.serverUrl = req_.config.serverUrl;
        }
        // Games on different platforms can share a file name ("Mortal Kombat (USA)"), and so a save
        // name: such a save cannot be told apart, so those games are skipped.
        for (const SaveSyncTarget& rom : downloadedRoms(req_.config.downloadDir)) {
            stemOwners_[lower(saveStemFor(romFilesIn(rom.romFolder)))]++;
        }
    }

    SaveSyncResult run() {
        SaveSyncResult result;
        result.generation = req_.generation;
        if (!stateError_.empty()) {
            for (const SaveSyncTarget& rom : req_.roms) {
                result.outcomes.push_back(outcome(Kind::Failed, rom, stateError_));
            }
            return result;
        }
        for (const SaveSyncTarget& rom : req_.roms) {
            SaveSyncOutcome out = syncOne(rom);
            logLine("Save sync: " + rom.title + ": " + describeOutcome(out));
            result.outcomes.push_back(out);
            if (notPermitted_) {
                result.notPermitted = true;
                break; // every other ROM would be refused too
            }
        }
        return result;
    }

private:
    static std::string lower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
        return s;
    }

    // The folder must be this server's ROM `romId`: after a server change the same id is another game.
    std::optional<SaveSyncOutcome> checkIdentity(const SaveSyncTarget& rom) {
        if (rom.romId.empty() || !std::all_of(rom.romId.begin(), rom.romId.end(), ::isdigit)) {
            return outcome(Kind::Skipped, rom, "its folder name does not end in a RomM id");
        }
        std::string name;
        const SaveApiResult looked = fetchRomName(req_.config, rom.romId, name);
        if (looked.status != SaveApiStatus::Ok) {
            notPermitted_ = looked.status == SaveApiStatus::NotPermitted;
            return outcome(Kind::Failed, rom, looked.error);
        }
        if (safePathComponent(name) != rom.title) {
            return outcome(Kind::Skipped, rom,
                           "RomM's game " + rom.romId + " is \"" + name + "\", not this folder's game");
        }
        return std::nullopt;
    }

    // A replacement interrupted between its two renames leaves the old save set aside: put it back
    // if nothing replaced it, else leave both for the user.
    std::optional<SaveSyncOutcome> recoverInterrupted(const SaveSyncTarget& rom, const std::string& stem) {
        const std::string suffix = kSetAsideSuffix;
        for (const std::string& aside : findInterruptedSaves(layout_.saveDir, stem)) {
            const std::string original = aside.substr(0, aside.size() - suffix.size());
            std::error_code ec;
            if (fs::exists(original, ec) || ec) {
                return outcome(Kind::Skipped, rom,
                               "a save from an interrupted sync is at " + aside +
                                   "; keep the right one and delete the other");
            }
            fs::rename(aside, original, ec);
            if (ec) {
                return outcome(Kind::Failed, rom, "could not restore " + aside + ": " + ec.message());
            }
            logWarn("Save sync: restored " + original + " after an interrupted sync");
        }
        return std::nullopt;
    }

    SaveSyncOutcome syncOne(const SaveSyncTarget& rom) {
        const std::string stem = saveStemFor(romFilesIn(rom.romFolder));
        if (stem.empty()) {
            return outcome(Kind::Skipped, rom, "no single file to name its save after (several .cue files?)");
        }
        if (stemOwners_[lower(stem)] > 1) {
            return outcome(Kind::Skipped, rom,
                           "another downloaded game is also named \"" + stem +
                               "\", so their saves cannot be told apart");
        }
        if (auto stop = checkIdentity(rom)) {
            return *stop;
        }
        if (auto stop = recoverInterrupted(rom, stem)) {
            return *stop;
        }
        const auto candidates = findSaveFiles(layout_.saveDir, stem);
        if (candidates.size() > 1) {
            return outcome(Kind::Skipped, rom,
                           std::to_string(candidates.size()) + " saves are named \"" + stem + "\"; keep only one");
        }
        std::optional<LocalSave> local;
        if (!candidates.empty()) {
            local = readLocalSave(candidates.front());
            if (!local) {
                return outcome(Kind::Failed, rom, "could not read " + candidates.front());
            }
        }
        std::optional<ServerSave> server;
        const SaveApiResult listed = fetchNewestSave(req_.config, rom.romId, server);
        if (listed.status != SaveApiStatus::Ok) {
            notPermitted_ = listed.status == SaveApiStatus::NotPermitted;
            return outcome(Kind::Failed, rom, listed.error);
        }
        const auto recordIt = state_.byRomId.find(rom.romId);
        const std::optional<SyncRecord> record =
            recordIt == state_.byRomId.end() ? std::nullopt : std::optional<SyncRecord>(recordIt->second);

        SyncAction action = decideSync(local, server, record);
        bool settledConflict = false;
        if (req_.forced) {
            // Act only on the saves the user chose between; anything newer is shown again.
            const bool sameServer = server && server->id == req_.shownServerId;
            const bool sameLocal = local && local->md5 == req_.shownLocalMd5;
            action = sameServer && sameLocal ? *req_.forced : SyncAction::Conflict;
            settledConflict = action != SyncAction::Conflict;
        } else if (action == SyncAction::Conflict) {
            action = resolveConflict(conflictPolicyFromString(req_.config.saveSyncConflict), *local, *server);
            settledConflict = action != SyncAction::Conflict;
        }
        switch (action) {
            case SyncAction::Nothing:
                return outcome(Kind::NoSave, rom);
            case SyncAction::InSync:
                remember(rom.romId, local->md5, *server);
                return outcome(Kind::InSync, rom);
            case SyncAction::Conflict: {
                SaveSyncOutcome out = outcome(Kind::Conflict, rom);
                out.local = local;
                out.server = server;
                return out;
            }
            case SyncAction::Upload:
                return upload(rom, local, server, settledConflict);
            case SyncAction::Download:
                return download(rom, local, server, stem);
        }
        return outcome(Kind::Failed, rom, "unknown action");
    }

    // `overwrite`: the console's save was chosen over RomM's newer one, so RomM must not refuse it.
    SaveSyncOutcome upload(const SaveSyncTarget& rom, const std::optional<LocalSave>& local,
                           const std::optional<ServerSave>& server, bool overwrite) {
        if (!local) {
            return outcome(Kind::Failed, rom, "there is no save on the console to upload");
        }
        std::ifstream in(local->path, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (md5Hex(bytes) != local->md5) {
            return outcome(Kind::Failed, rom, "the save changed while it was being read; try again");
        }
        ServerSave uploaded;
        const SaveApiResult sent = uploadSave(req_.config, rom.romId, fs::path(local->path).filename().string(), bytes,
                                              req_.config.saveVersionsKept, overwrite, uploaded);
        if (sent.status == SaveApiStatus::Conflict) {
            SaveSyncOutcome out = outcome(Kind::Conflict, rom, sent.error);
            out.local = local;
            out.server = server;
            return out;
        }
        if (sent.status != SaveApiStatus::Ok) {
            notPermitted_ = sent.status == SaveApiStatus::NotPermitted;
            return outcome(Kind::Failed, rom, sent.error);
        }
        if (uploaded.md5.empty()) {
            uploaded.md5 = local->md5;
        }
        remember(rom.romId, local->md5, uploaded);
        return outcome(Kind::Uploaded, rom);
    }

    SaveSyncOutcome download(const SaveSyncTarget& rom, const std::optional<LocalSave>& local,
                             const std::optional<ServerSave>& server, const std::string& stem) {
        if (!server) {
            return outcome(Kind::Failed, rom, "RomM has no save for this game");
        }
        std::string path;
        if (local) {
            path = local->path;
        } else if (!layout_.sortedByCore) {
            path = layout_.saveDir + "/" + stem + extensionOf(server->fileName);
        } else {
            // RetroArch keeps each core's saves in its own folder, and which core runs this game is
            // not known here. Once the game has been started there, its save exists and is found.
            return outcome(Kind::Skipped, rom, "start the game once in RetroArch, then sync again");
        }
        std::string bytes;
        const SaveApiResult got = downloadSave(req_.config, *server, bytes);
        if (got.status != SaveApiStatus::Ok) {
            notPermitted_ = got.status == SaveApiStatus::NotPermitted;
            return outcome(Kind::Failed, rom, got.error);
        }
        if (server->md5.empty()) {
            return outcome(Kind::Failed, rom, "RomM gave no checksum for its save, so it cannot be checked");
        }
        const std::string md5 = md5Hex(bytes);
        if (md5 != server->md5 || (server->sizeBytes > 0 && bytes.size() != server->sizeBytes)) {
            return outcome(Kind::Failed, rom, "the downloaded save did not match RomM's checksum; nothing was changed");
        }
        std::string err;
        if (!writeSaveSafely(path, bytes, req_.backupsDir + "/" + rom.romId, err)) {
            return outcome(Kind::Failed, rom, err);
        }
        remember(rom.romId, md5, *server);
        return outcome(Kind::Downloaded, rom);
    }

    void remember(const std::string& romId, const std::string& localMd5, const ServerSave& server) {
        state_.byRomId[romId] = SyncRecord{localMd5, server.md5, server.id};
        std::string err;
        if (!saveSyncState(req_.statePath, state_, err)) {
            logWarn("Save sync: " + err);
        }
    }

    const SaveSyncRequest& req_;
    RetroArchSaveLayout layout_;
    SyncState state_;
    std::string stateError_;
    std::map<std::string, int> stemOwners_; // lower-cased save name -> downloaded games with it
    bool notPermitted_{false};
};

} // namespace

std::vector<SaveSyncTarget> downloadedRoms(const std::string& downloadDir) {
    std::vector<SaveSyncTarget> roms;
    std::error_code ec;
    for (fs::directory_iterator platform(downloadDir, ec); !ec && platform != fs::directory_iterator();
         platform.increment(ec)) {
        std::error_code entryEc;
        // "switch" holds native Switch games, which RetroArch does not run.
        const std::string platformName = platform->path().filename().string();
        if (!platform->is_directory(entryEc) || platformName == "temp" || platformName == "switch") {
            continue;
        }
        std::error_code romEc;
        for (fs::directory_iterator rom(platform->path(), romEc); !romEc && rom != fs::directory_iterator();
             rom.increment(romEc)) {
            if (!rom->is_directory(entryEc)) {
                continue;
            }
            // Folders are named "<Title>_<romId>" (filesystem.cpp, romFolderName).
            const std::string name = rom->path().filename().string();
            const size_t underscore = name.find_last_of('_');
            if (underscore == std::string::npos || underscore + 1 >= name.size()) {
                continue;
            }
            roms.push_back({name.substr(underscore + 1), name.substr(0, underscore), rom->path().string()});
        }
    }
    return roms;
}

SaveSyncResult runSaveSync(const SaveSyncRequest& request) {
    return SyncRun(request).run();
}

std::string describeOutcome(const SaveSyncOutcome& outcome) {
    switch (outcome.kind) {
        case Kind::Uploaded:
            return "Uploaded the console's save";
        case Kind::Downloaded:
            return "Downloaded RomM's save (the old one is backed up)";
        case Kind::InSync:
            return "Already in sync";
        case Kind::NoSave:
            return "No save on either side";
        case Kind::Conflict:
            return "Both saves changed: choose which to keep";
        case Kind::Skipped:
            return "Skipped: " + outcome.detail;
        case Kind::Failed:
            return "Failed: " + outcome.detail;
    }
    return std::string();
}

} // namespace romm
