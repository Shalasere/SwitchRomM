#include "catch.hpp"

#include "romm/download_manager.hpp"

#include <chrono>
#include <filesystem>
#include <thread>

namespace {

namespace fs = std::filesystem;

romm::QueueItem makeItem(const std::string& id, uint64_t size, const std::string& url = "") {
    romm::QueueItem item;
    item.game.id = id;
    item.game.title = "Game " + id;
    item.game.platformSlug = "gba";
    item.game.fileId = "f" + id;
    item.game.fsName = "game" + id + ".gba";
    item.game.downloadUrl = url.empty() ? "http://127.0.0.1:1/" + id : url;
    item.game.sizeBytes = size;
    item.bundle.romId = id;
    item.bundle.title = item.game.title;
    item.bundle.platformSlug = "gba";
    romm::DownloadFileSpec file;
    file.fileId = item.game.fileId;
    file.name = item.game.fsName;
    file.url = item.game.downloadUrl;
    file.sizeBytes = size;
    item.bundle.files.push_back(file);
    return item;
}

// A scratch folder for one test, removed afterwards.
struct ScratchDir {
    fs::path path;

    explicit ScratchDir(const std::string& name) : path(fs::current_path() / name) {
        fs::remove_all(path);
        fs::create_directories(path);
    }

    ~ScratchDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    std::string state() const { return (path / "queue_state.json").string(); }
};

bool waitUntilIdle(romm::DownloadManager& downloads) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (downloads.running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    downloads.reapIfDone();
    return !downloads.running();
}

} // namespace

TEST_CASE("download manager refuses a ROM that is already queued") {
    ScratchDir dir("tmp_dm_dedupe");
    romm::DownloadManager downloads(dir.state());
    REQUIRE(downloads.enqueue(makeItem("1", 100)));
    REQUIRE_FALSE(downloads.enqueue(makeItem("1", 100)));
    REQUIRE(downloads.enqueue(makeItem("2", 50)));
    REQUIRE(downloads.queueSize() == 2);
}

TEST_CASE("download manager moves and removes only waiting items") {
    ScratchDir dir("tmp_dm_reorder");
    romm::DownloadManager downloads(dir.state());
    downloads.enqueue(makeItem("1", 10));
    downloads.enqueue(makeItem("2", 20));
    downloads.enqueue(makeItem("3", 30));
    const uint64_t before = downloads.revision();

    REQUIRE(downloads.swapPending(0, 2));
    REQUIRE(downloads.revision() > before);
    auto rows = downloads.snapshot(0, 10, 0).rows;
    REQUIRE(rows[0].game.id == "3");
    REQUIRE(rows[2].game.id == "1");

    // Positions shift as items finish, so the UI follows a picked-up ROM by id.
    REQUIRE(downloads.indexOf("1") == 2u);
    REQUIRE(downloads.idAt(0) == "3");
    REQUIRE_FALSE(downloads.indexOf("missing").has_value());
    REQUIRE(downloads.idAt(9).empty());

    std::string removed;
    REQUIRE(downloads.removePending(1, &removed));
    REQUIRE(removed == "Game 2");
    REQUIRE(downloads.queueSize() == 2);
    REQUIRE_FALSE(downloads.removePending(5));
    REQUIRE(downloads.firstPendingIndex() == 0);
}

TEST_CASE("download manager totals count every queued item once") {
    ScratchDir dir("tmp_dm_totals");
    romm::DownloadManager downloads(dir.state());
    downloads.enqueue(makeItem("1", 100));
    romm::QueueItem noFiles = makeItem("2", 40);
    noFiles.bundle.files.clear(); // falls back to the game's size
    downloads.enqueue(noFiles);

    const romm::DownloadProgress progress = downloads.progress();
    REQUIRE(progress.totalBytes == 140);
    REQUIRE(progress.totalDone == 0);
    REQUIRE_FALSE(progress.running);

    const romm::QueueSnapshot snap = downloads.snapshot(1, 10, 3);
    REQUIRE(snap.queueCount == 2);
    REQUIRE(snap.queueTotalBytes == 140);
    REQUIRE(snap.rowsStart == 1);
    REQUIRE(snap.rows.size() == 1);
}

TEST_CASE("download manager saves the queue and restores it on the next launch") {
    ScratchDir dir("tmp_dm_persist");
    romm::Config cfg;
    cfg.downloadDir = (dir.path / "roms").string();
    {
        romm::DownloadManager downloads(dir.state());
        downloads.enqueue(makeItem("7", 70));
        downloads.enqueue(makeItem("8", 80));
        downloads.persist();
    }
    romm::DownloadManager restored(dir.state());
    restored.loadSaved(cfg);
    REQUIRE(restored.queueSize() == 2);
    const auto states = restored.statesById();
    REQUIRE(states.at("7") == romm::QueueState::Pending);
    // A restored ROM is still "already queued".
    REQUIRE_FALSE(restored.enqueue(makeItem("7", 70)));
}

TEST_CASE("download manager records a failed run and lets the ROM be queued again") {
    ScratchDir dir("tmp_dm_failure");
    romm::Config cfg;
    cfg.downloadDir = (dir.path / "roms").string();
    cfg.httpTimeoutSeconds = 2;
    romm::DownloadManager downloads(dir.state());
    downloads.enqueue(makeItem("1", 100)); // port 1 refuses the connection

    REQUIRE(downloads.start(cfg));
    REQUIRE_FALSE(downloads.start(cfg)); // one run at a time
    REQUIRE(waitUntilIdle(downloads));

    const romm::DownloadProgress progress = downloads.progress();
    REQUIRE(progress.failed);
    REQUIRE_FALSE(progress.completed);
    REQUIRE_FALSE(progress.error.empty());
    REQUIRE(progress.totalBytes == progress.totalDone); // nothing reached the SD card, and nothing is owed
    REQUIRE(downloads.queueEmpty());

    const romm::QueueSnapshot snap = downloads.snapshot(0, 10, 3);
    REQUIRE(snap.failedCount == 1);
    REQUIRE(snap.recentFailed.size() == 1);
    REQUIRE(snap.recentFailed[0].state == romm::QueueState::Failed);
    REQUIRE(downloads.statesById().at("1") == romm::QueueState::Failed);

    // A failure does not block a retry, and new work clears the run's verdict.
    REQUIRE(downloads.enqueue(makeItem("1", 100)));
    REQUIRE_FALSE(downloads.progress().completed);
}

TEST_CASE("download manager does not start with an empty queue") {
    ScratchDir dir("tmp_dm_empty");
    romm::Config cfg;
    cfg.downloadDir = (dir.path / "roms").string();
    romm::DownloadManager downloads(dir.state());
    REQUIRE_FALSE(downloads.start(cfg));
    REQUIRE_FALSE(downloads.running());
}
