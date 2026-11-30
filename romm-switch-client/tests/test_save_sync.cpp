#include "catch.hpp"

#include "romm/save_api.hpp"
#include "romm/save_files.hpp"
#include "romm/save_sync.hpp"
#include "romm/save_sync_job.hpp"
#include "romm/settings.hpp"

#include <filesystem>
#include <fstream>
#include <random>

namespace {

namespace fs = std::filesystem;

romm::LocalSave local(const std::string& md5, int64_t mtime = 0) {
    romm::LocalSave save;
    save.path = "x.srm";
    save.md5 = md5;
    save.modifiedAt = mtime;
    return save;
}

romm::ServerSave server(const std::string& md5, const std::string& updatedAt = "") {
    romm::ServerSave save;
    save.id = "1";
    save.md5 = md5;
    save.updatedAt = updatedAt;
    return save;
}

struct TempDir {
    fs::path path;

    TempDir() {
        path = fs::temp_directory_path() / ("romm_saves_" + std::to_string(std::random_device{}()));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeFile(const fs::path& path, const std::string& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("save sync decisions follow what changed since the last sync") {
    using romm::SyncAction;
    const romm::SyncRecord record{"aaa", "sss", "1"};
    REQUIRE(romm::decideSync(std::nullopt, std::nullopt, std::nullopt) == SyncAction::Nothing);
    REQUIRE(romm::decideSync(local("aaa"), std::nullopt, std::nullopt) == SyncAction::Upload);
    REQUIRE(romm::decideSync(std::nullopt, server("sss"), std::nullopt) == SyncAction::Download);
    REQUIRE(romm::decideSync(local("same"), server("same"), std::nullopt) == SyncAction::InSync);
    // Never synced and different: only the user knows which is right.
    REQUIRE(romm::decideSync(local("aaa"), server("sss"), std::nullopt) == SyncAction::Conflict);
    REQUIRE(romm::decideSync(local("new"), server("sss"), record) == SyncAction::Upload);
    REQUIRE(romm::decideSync(local("aaa"), server("newer"), record) == SyncAction::Download);
    REQUIRE(romm::decideSync(local("new"), server("newer"), record) == SyncAction::Conflict);
}

TEST_CASE("conflict rules settle a conflict or leave it to the user") {
    using romm::ConflictPolicy;
    using romm::SyncAction;
    const auto l = local("a", 2000000000); // 2033
    const auto s = server("b", "2026-11-29T20:05:24.123456+00:00");
    REQUIRE(romm::resolveConflict(ConflictPolicy::Ask, l, s) == SyncAction::Conflict);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Server, l, s) == SyncAction::Download);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Console, l, s) == SyncAction::Upload);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, l, s) == SyncAction::Upload);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, local("a", 1000000000), s) == SyncAction::Download);
    // A console without a usable time cannot be compared.
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, local("a", 0), s) == SyncAction::Conflict);
    // Times closer than the margin are left to the user.
    const int64_t serverAt = *romm::parseIsoTime(s.updatedAt);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, local("a", serverAt + 300), s) == SyncAction::Conflict);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, local("a", serverAt - 300), s) == SyncAction::Conflict);
    REQUIRE(romm::resolveConflict(ConflictPolicy::Newest, local("a", serverAt + 900), s) == SyncAction::Upload);
    REQUIRE(romm::conflictPolicyFromString("bogus") == ConflictPolicy::Ask);
}

TEST_CASE("RomM's times are read as UTC with their offset") {
    REQUIRE(romm::parseIsoTime("1970-01-01T00:00:00Z") == 0);
    REQUIRE(romm::parseIsoTime("2026-11-29T20:05:24") == 1795982724);
    REQUIRE(romm::parseIsoTime("2026-11-29T20:05:24.5+00:00") == 1795982724);
    REQUIRE(romm::parseIsoTime("2026-11-29T22:05:24+02:00") == 1795982724);
    REQUIRE_FALSE(romm::parseIsoTime("yesterday"));
}

TEST_CASE("a ROM's save is named after the file RetroArch loads") {
    REQUIRE(romm::saveStemFor({{"Game (Disc 1).bin", 500}, {"Game (Disc 1).cue", 1}, {"Game.m3u", 1}}) == "Game");
    REQUIRE(romm::saveStemFor({{"Track 01.bin", 500}, {"Game.cue", 1}}) == "Game");
    REQUIRE(romm::saveStemFor({{"Pokemon Emerald.gba", 16}}) == "Pokemon Emerald");
    REQUIRE(romm::saveStemFor({{"small.txt", 1}, {"big.iso", 900}}) == "big");
    REQUIRE(romm::saveStemFor({}).empty());
    // Two sheets and no playlist: which one RetroArch loads is unknown.
    REQUIRE(romm::saveStemFor({{"A.cue", 1}, {"B.cue", 1}, {"A.bin", 500}}).empty());
}

TEST_CASE("RetroArch's save folder comes from retroarch.cfg") {
    auto layout = romm::readRetroArchSaveLayout("");
    REQUIRE(layout.saveDir == "sdmc:/retroarch/cores/savefiles");
    REQUIRE(layout.sortedByCore);
    layout = romm::readRetroArchSaveLayout(
        "savefile_directory = \"/retroarch/saves/\"\nsort_savefiles_enable = \"false\"\n");
    REQUIRE(layout.saveDir == "sdmc:/retroarch/saves");
    REQUIRE_FALSE(layout.sortedByCore);
    layout = romm::readRetroArchSaveLayout("savefile_directory = \"default\"\n");
    REQUIRE(layout.saveDir == "sdmc:/retroarch/cores/savefiles");
    layout = romm::readRetroArchSaveLayout(
        "sort_savefiles_enable = \"false\"\nsort_savefiles_by_content_enable = \"true\"\n");
    REQUIRE(layout.sortedByCore);
}

TEST_CASE("MD5 matches RomM's content hash") {
    REQUIRE(romm::md5Hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    REQUIRE(romm::md5Hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
}

TEST_CASE("saves are found in the save folder and core folders, ignoring case") {
    TempDir dir;
    writeFile(dir.path / "mGBA" / "Pokemon Emerald.srm", "save");
    writeFile(dir.path / "mGBA" / "Other Game.srm", "x");
    writeFile(dir.path / "Pokemon Emerald.state", "not a save");
    const auto found = romm::findSaveFiles(dir.path.string(), "pokemon emerald");
    REQUIRE(found.size() == 1);
    REQUIRE(fs::path(found.front()).filename() == "Pokemon Emerald.srm");
    const auto save = romm::readLocalSave(found.front());
    REQUIRE(save);
    REQUIRE(save->md5 == romm::md5Hex("save"));
    REQUIRE(save->sizeBytes == 4);
}

TEST_CASE("replacing a save keeps a backup and leaves no temporary files") {
    TempDir dir;
    const fs::path save = dir.path / "saves" / "Game.srm";
    writeFile(save, "old");
    std::string err;
    REQUIRE(romm::writeSaveSafely(save.string(), "new", (dir.path / "backups").string(), err));
    REQUIRE(readFile(save) == "new");
    size_t backups = 0;
    for (const auto& entry : fs::directory_iterator(dir.path / "backups")) {
        REQUIRE(readFile(entry.path()) == "old");
        ++backups;
    }
    REQUIRE(backups == 1);
    for (const auto& entry : fs::directory_iterator(dir.path / "saves")) {
        REQUIRE(entry.path().filename() == "Game.srm");
    }
    // A new save needs no backup.
    REQUIRE(romm::writeSaveSafely((dir.path / "saves" / "New.srm").string(), "fresh", (dir.path / "b2").string(), err));
    REQUIRE_FALSE(fs::exists(dir.path / "b2"));
}

TEST_CASE("a save left aside by an interrupted replacement is found and blocks another") {
    TempDir dir;
    const fs::path save = dir.path / "mGBA" / "Game.srm";
    writeFile(save, "current");
    writeFile(dir.path / "mGBA" / (std::string("Game.srm") + romm::kSetAsideSuffix), "older");
    const auto aside = romm::findInterruptedSaves(dir.path.string(), "game");
    REQUIRE(aside.size() == 1);
    std::string err;
    REQUIRE_FALSE(romm::writeSaveSafely(save.string(), "new", (dir.path / "backups").string(), err));
    REQUIRE(readFile(save) == "current");
    REQUIRE(romm::findSaveFiles(dir.path.string(), "Game").size() == 1);
}

TEST_CASE("the record of past syncs round-trips") {
    TempDir dir;
    romm::SyncState state;
    state.byRomId["4321"] = {"local", "server", "77"};
    std::string err;
    const std::string path = (dir.path / "save_sync.json").string();
    REQUIRE(romm::saveSyncState(path, state, err));
    romm::SyncState back;
    REQUIRE(romm::loadSyncState(path, back, err));
    REQUIRE(back.byRomId.at("4321").serverId == "77");
    REQUIRE(back.byRomId.at("4321").localMd5 == "local");
    romm::SyncState none;
    REQUIRE(romm::loadSyncState((dir.path / "missing.json").string(), none, err));
    REQUIRE(none.byRomId.empty());
}

TEST_CASE("the newest of RomM's saves is picked by its time") {
    std::optional<romm::ServerSave> newest;
    std::string err;
    REQUIRE(romm::newestSaveFromJson(R"([
        {"id": 5, "emulator": "retroarch", "file_name": "a [2026-11-01].srm", "content_hash": "AA", "updated_at": "2026-11-01T10:00:00+00:00", "file_size_bytes": 8},
        {"id": 9, "emulator": "retroarch", "file_name": "a [2026-11-20].srm", "content_hash": "BB", "updated_at": "2026-11-20T10:00:00+00:00", "file_size_bytes": 8},
        {"id": 11, "emulator": "mgba", "file_name": "a.sav", "content_hash": "CC", "updated_at": "2026-11-25T10:00:00+00:00", "file_size_bytes": 8},
        {"id": 12, "emulator": "retroarch", "missing_from_fs": true, "file_name": "a.srm", "content_hash": "DD", "updated_at": "2026-11-26T10:00:00+00:00", "file_size_bytes": 8}
    ])",
                                     newest, err));
    REQUIRE(newest);
    REQUIRE(newest->id == "9");
    REQUIRE(newest->md5 == "bb");
    REQUIRE(romm::newestSaveFromJson("[]", newest, err));
    REQUIRE_FALSE(newest);
}

TEST_CASE("save sync settings appear once save sync is on") {
    romm::Config cfg;
    auto count = romm::settingRows(cfg).size();
    cfg.saveSync = true;
    REQUIRE(romm::settingRows(cfg).size() == count + 2);
    romm::stepSetting(cfg, romm::SettingId::SaveSyncConflict, 1);
    REQUIRE(cfg.saveSyncConflict == "newest");
    REQUIRE_FALSE(romm::stepSetting(cfg, romm::SettingId::SyncAllSaves, 1));
}

TEST_CASE("downloaded games are found by folder, leaving out native Switch games") {
    TempDir dir;
    writeFile(dir.path / "gb" / "Alfred Chicken_11" / "Alfred Chicken (USA).gb", "rom");
    writeFile(dir.path / "switch" / "A Short Hike_3987" / "game.nsp", "nsp");
    writeFile(dir.path / "temp" / "gb" / "Partial_12" / "manifest.json", "{}");
    const auto roms = romm::downloadedRoms(dir.path.string());
    REQUIRE(roms.size() == 1);
    REQUIRE(roms.front().romId == "11");
    REQUIRE(roms.front().title == "Alfred Chicken");
    REQUIRE(romm::saveStemFor(romm::romFilesIn(roms.front().romFolder)) == "Alfred Chicken (USA)");
}
