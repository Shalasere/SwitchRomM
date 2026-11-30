// Runs one real save sync (save_sync_job.cpp) against the local fixture server in
// integration_save_sync.py. Prints the outcome for the script to check.
#include "romm/save_sync_job.hpp"

#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) {
        return 2;
    }
    const std::string work = argv[2];
    romm::SaveSyncRequest req;
    req.config.serverUrl = argv[1];
    req.config.apiToken = "fixture-token";
    req.config.httpTimeoutSeconds = 5;
    req.config.saveSync = true;
    req.config.retroarchSavesDir = work + "/saves";
    req.statePath = work + "/save_sync.json";
    req.backupsDir = work + "/backups";
    req.retroarchConfigPath = work + "/retroarch.cfg";
    req.config.downloadDir = work + "/roms";
    req.roms = romm::downloadedRoms(work + "/roms");
    if (argc > 3) {
        req.forced = std::string(argv[3]) == "upload" ? romm::SyncAction::Upload : romm::SyncAction::Download;
        req.shownServerId = argc > 4 ? argv[4] : "";
        req.shownLocalMd5 = argc > 5 ? argv[5] : "";
    }
    const romm::SaveSyncResult result = romm::runSaveSync(req);
    for (const auto& out : result.outcomes) {
        static const char* names[] = {"Uploaded", "Downloaded", "InSync", "NoSave", "Conflict", "Skipped", "Failed"};
        std::cout << names[static_cast<int>(out.kind)] << " " << out.rom.romId << " " << out.detail << "\n";
    }
    std::cout << (result.notPermitted ? "notPermitted\n" : "");
    return 0;
}
