#include "catch.hpp"

#include "romm/queue_store.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

namespace {

// The queue and history the store reads and writes.
struct Lists {
    std::vector<romm::QueueItem> queue;
    std::vector<romm::QueueItem> history;
};

romm::QueueItem makeQueueItem(const std::string& id, const std::string& title, const std::string& slug,
                              const std::string& fsName) {
    romm::QueueItem qi;
    qi.state = romm::QueueState::Pending;
    qi.game.id = id;
    qi.game.title = title;
    qi.game.platformSlug = slug;
    qi.game.fsName = fsName;
    qi.game.fileId = "file_" + id;
    qi.game.downloadUrl = "http://example.com/" + fsName;
    qi.game.sizeBytes = 1024;

    qi.bundle.romId = qi.game.id;
    qi.bundle.title = qi.game.title;
    qi.bundle.platformSlug = qi.game.platformSlug;
    qi.bundle.mode = "single_best";
    romm::DownloadFileSpec file{};
    file.fileId = qi.game.fileId;
    file.name = qi.game.fsName;
    file.url = qi.game.downloadUrl;
    file.sizeBytes = qi.game.sizeBytes;
    qi.bundle.files.push_back(std::move(file));
    return qi;
}

} // namespace

TEST_CASE("queue store save/load roundtrip") {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::current_path() / "tmp_queue_store_roundtrip";
    const fs::path queuePath = tempDir / "queue_state.json";
    fs::create_directories(tempDir);

    Lists st;
    {
        st.queue.push_back(makeQueueItem("100", "Roundtrip", "switch", "roundtrip.xci"));
    }

    std::string err;
    REQUIRE(romm::saveQueueState(st.queue, err, queuePath.string()));
    REQUIRE(err.empty());

    Lists loaded;
    romm::Config cfg;
    cfg.downloadDir = (tempDir / "downloads").string();
    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(err.empty());
    REQUIRE(loaded.queue.size() == 1);
    REQUIRE(loaded.queue[0].game.id == "100");
    REQUIRE(loaded.queue[0].bundle.files.size() == 1);

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}

TEST_CASE("queue store load skips completed-on-disk items") {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::current_path() / "tmp_queue_store_completed";
    const fs::path queuePath = tempDir / "queue_state.json";
    const fs::path downloadRoot = tempDir / "downloads";
    fs::create_directories(tempDir);

    Lists st;
    {
        st.queue.push_back(makeQueueItem("42", "Complete Me", "switch", "complete.xci"));
    }
    std::string err;
    REQUIRE(romm::saveQueueState(st.queue, err, queuePath.string()));
    REQUIRE(err.empty());

    // Simulate completed output: <downloadDir>/<platform>/<title_id>/...
    const fs::path completedDir = downloadRoot / "switch" / "Complete Me_42";
    fs::create_directories(completedDir);
    std::ofstream(completedDir / "dummy.bin").put('x');

    Lists loaded;
    romm::Config cfg;
    cfg.downloadDir = downloadRoot.string();
    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(err.empty());
    REQUIRE(loaded.queue.empty());

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}

TEST_CASE("queue store load skips duplicates only for terminal history states") {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::current_path() / "tmp_queue_store_history";
    const fs::path queuePath = tempDir / "queue_state.json";
    fs::create_directories(tempDir);

    Lists src;
    {
        src.queue.push_back(makeQueueItem("900", "Dup", "switch", "dup.xci"));
    }

    std::string err;
    REQUIRE(romm::saveQueueState(src.queue, err, queuePath.string()));
    REQUIRE(err.empty());

    Lists loaded;
    {
        auto qi = makeQueueItem("900", "Dup", "switch", "dup.xci");
        qi.state = romm::QueueState::Resumable;
        loaded.history.push_back(std::move(qi));
    }
    romm::Config cfg;
    cfg.downloadDir = (tempDir / "downloads").string();

    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(err.empty());
    REQUIRE(loaded.queue.size() == 1);
    REQUIRE(loaded.history.size() == 1);

    {
        loaded.queue.clear();
        auto done = makeQueueItem("900", "Dup", "switch", "dup.xci");
        done.state = romm::QueueState::Completed;
        loaded.history.push_back(std::move(done));
    }
    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(err.empty());
    REQUIRE(loaded.queue.empty());

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}

TEST_CASE("queue store replaces the snapshot and recovers an interrupted swap") {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::current_path() / "tmp_queue_store_swap";
    const fs::path queuePath = tempDir / "queue_state.json";
    fs::create_directories(tempDir);

    Lists st;
    {
        st.queue.push_back(makeQueueItem("100", "First", "switch", "first.xci"));
    }
    std::string err;
    REQUIRE(romm::saveQueueState(st.queue, err, queuePath.string()));
    {
        st.queue.push_back(makeQueueItem("101", "Second", "switch", "second.xci"));
    }
    // A second save must replace the existing file (no overwrite-rename assumptions).
    REQUIRE(romm::saveQueueState(st.queue, err, queuePath.string()));
    REQUIRE_FALSE(fs::exists(tempDir / "queue_state.json.tmp"));

    // Simulate a stop between "remove old" and "rename new": only the .tmp remains.
    fs::rename(queuePath, tempDir / "queue_state.json.tmp");
    Lists loaded;
    romm::Config cfg;
    cfg.downloadDir = (tempDir / "downloads").string();
    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(loaded.queue.size() == 2);

    // An empty queue clears both files so nothing stale is restored later.
    Lists empty;
    REQUIRE(romm::saveQueueState(empty.queue, err, queuePath.string()));
    REQUIRE_FALSE(fs::exists(queuePath));
    REQUIRE_FALSE(fs::exists(tempDir / "queue_state.json.tmp"));

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}

TEST_CASE("queue store keeps different ROMs that share a file name") {
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::current_path() / "tmp_queue_store_shared_name";
    const fs::path queuePath = tempDir / "queue_state.json";
    fs::create_directories(tempDir);

    Lists st;
    {
        for (const char* id : {"201", "202", "203"}) {
            st.queue.push_back(makeQueueItem(id, std::string("PS1 game ") + id, "psx", "EBOOT.PBP"));
        }
    }
    std::string err;
    REQUIRE(romm::saveQueueState(st.queue, err, queuePath.string()));

    Lists loaded;
    romm::Config cfg;
    cfg.downloadDir = (tempDir / "downloads").string();
    REQUIRE(romm::loadQueueState(cfg, loaded.queue, loaded.history, err, queuePath.string()));
    REQUIRE(loaded.queue.size() == 3);

    std::error_code ec;
    fs::remove_all(tempDir, ec);
}
