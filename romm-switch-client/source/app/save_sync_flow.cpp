#include "romm/app/save_sync_flow.hpp"

#include "romm/app/app.hpp"
#include "romm/filesystem.hpp"
#include "romm/logger.hpp"

#include <SDL2/SDL.h>

#include <ctime>
#include <filesystem>

namespace romm {

namespace {

std::string localTime(int64_t seconds) {
    if (seconds <= 0) {
        return "unknown time";
    }
    const std::time_t t = static_cast<std::time_t>(seconds);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M UTC", &tm);
    return buf;
}

std::string serverTime(const std::string& iso) {
    const auto seconds = parseIsoTime(iso);
    return seconds ? localTime(*seconds) : iso;
}

void submit(App& app, std::vector<SaveSyncTarget> roms, std::optional<SyncAction> forced = std::nullopt,
            const SaveConflictPrompt* shown = nullptr) {
    Status& status = app.status;
    if (status.currentView != Status::View::SAVE_SYNC) {
        status.prevSaveSyncView = status.currentView;
    }
    status.currentView = Status::View::SAVE_SYNC;
    status.saveSyncInFlight = true;
    status.saveSyncConflict.reset();
    status.saveSyncLines = {roms.size() == 1 ? "Syncing the save for " + roms.front().title + "..."
                                             : "Syncing saves for " + std::to_string(roms.size()) + " games..."};
    setNetBusy(status, "Syncing saves...", SDL_GetTicks());
    SaveSyncRequest req;
    req.config = app.session.snapshot();
    req.roms = std::move(roms);
    req.forced = forced;
    if (shown) {
        req.shownServerId = shown->serverId;
        req.shownLocalMd5 = shown->localMd5;
    }
    req.generation = ++app.saveSync.generation;
    app.saveSync.jobs.submit(std::move(req));
    app.viewChangedThisFrame = true;
}

bool saveSyncAvailable(App& app) {
    if (!app.config.saveSync) {
        return false;
    }
    if (app.status.saveSyncInFlight) {
        logLine("Save sync already running.");
        return false;
    }
    return true;
}

} // namespace

void startSaveSyncWorker(SaveSyncWorker& worker) {
    worker.jobs.start(runSaveSync);
}

void syncSelectedRomSave(App& app) {
    if (!saveSyncAvailable(app)) {
        return;
    }
    Status& status = app.status;
    const int sel = status.selectedRomIndex;
    if (sel < 0 || sel >= static_cast<int>(status.roms.size())) {
        return;
    }
    const Game& game = status.roms[static_cast<size_t>(sel)];
    SaveSyncTarget target{game.id, game.title, romFinalDir(app.config, game)};
    std::error_code ec;
    if (!std::filesystem::is_directory(target.romFolder, ec)) {
        status.prevSaveSyncView = status.currentView;
        status.currentView = Status::View::SAVE_SYNC;
        status.saveSyncConflict.reset();
        status.saveSyncLines = {"Download " + game.title + " first: saves are synced for downloaded games."};
        app.viewChangedThisFrame = true;
        return;
    }
    submit(app, {target}, std::nullopt);
}

void syncAllSaves(App& app) {
    if (!saveSyncAvailable(app)) {
        return;
    }
    auto roms = downloadedRoms(app.config.downloadDir);
    if (roms.empty()) {
        app.status.settingsMessage = "No downloaded games to sync.";
        return;
    }
    submit(app, std::move(roms), std::nullopt);
}

void pollSaveSync(App& app) {
    auto result = app.saveSync.jobs.pollResult();
    if (!result || result->generation != app.saveSync.generation) {
        return;
    }
    Status& status = app.status;
    status.saveSyncInFlight = false;
    clearNetBusy(status);
    status.saveSyncLines.clear();
    size_t conflicts = 0;
    // Syncing many games: a count, then only the games that changed or need attention (every
    // game's result is in the log).
    const bool many = result->outcomes.size() > 1;
    size_t quiet = 0;
    for (const SaveSyncOutcome& out : result->outcomes) {
        conflicts += out.kind == SaveSyncOutcome::Kind::Conflict ? 1 : 0;
        if (many && (out.kind == SaveSyncOutcome::Kind::InSync || out.kind == SaveSyncOutcome::Kind::NoSave)) {
            ++quiet;
            continue;
        }
        status.saveSyncLines.push_back(out.rom.title + ": " + describeOutcome(out));
    }
    if (many) {
        status.saveSyncLines.insert(status.saveSyncLines.begin(), std::to_string(result->outcomes.size()) +
                                                                      " games checked; " + std::to_string(quiet) +
                                                                      " already in sync or without a save.");
    }
    if (result->notPermitted) {
        status.saveSyncLines.push_back("Pair again (Minus, then A) and approve it in RomM so it grants save access.");
    }
    // One game in conflict under the "ask" rule: offer the choice here. Several: say where to settle them.
    const SaveSyncOutcome* only = result->outcomes.size() == 1 ? &result->outcomes.front() : nullptr;
    if (only && only->kind == SaveSyncOutcome::Kind::Conflict && only->local && only->server) {
        SaveConflictPrompt prompt;
        prompt.rom = only->rom;
        prompt.consoleLine = "Console: " + std::to_string(only->local->sizeBytes) + " bytes, changed " +
                             localTime(only->local->modifiedAt);
        prompt.serverLine = "RomM: " + std::to_string(only->server->sizeBytes) + " bytes, uploaded " +
                            serverTime(only->server->updatedAt);
        prompt.serverId = only->server->id;
        prompt.localMd5 = only->local->md5;
        status.saveSyncConflict = prompt;
        status.saveSyncChoice = 0;
    } else if (conflicts > 0) {
        status.saveSyncLines.push_back("Open a game in conflict and press X to choose which save to keep.");
    }
    app.viewChangedThisFrame = true;
}

bool onSaveSyncAction(App& app, Action action) {
    Status& status = app.status;
    if (status.saveSyncConflict) {
        switch (action) {
            case Action::Left:
            case Action::Right:
                status.saveSyncChoice = status.saveSyncChoice == 0 ? 1 : 0;
                return true;
            case Action::Select: {
                const SaveConflictPrompt shown = *status.saveSyncConflict;
                const SaveSyncTarget rom = shown.rom;
                const SyncAction choice = status.saveSyncChoice == 0 ? SyncAction::Upload : SyncAction::Download;
                logLine("Save sync conflict for " + rom.title + ": keeping " +
                        (choice == SyncAction::Upload ? "the console's save" : "RomM's save"));
                submit(app, {rom}, choice, &shown);
                return true;
            }
            case Action::Back:
                status.saveSyncConflict.reset();
                status.saveSyncLines.push_back("Left both saves as they are.");
                return true;
            default:
                return false;
        }
    }
    if (action == Action::Back && !status.saveSyncInFlight) {
        status.currentView = status.prevSaveSyncView;
        app.viewChangedThisFrame = true;
        return true;
    }
    return false;
}

} // namespace romm
