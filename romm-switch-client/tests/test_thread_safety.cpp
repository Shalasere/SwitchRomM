#include "catch.hpp"
#include "romm/status.hpp"
#include "romm/models.hpp"
#include <thread>
#include <atomic>

// Basic multithreaded smoke to ensure mutex-guarded access patterns hold up under concurrent reads/writes.
TEST_CASE("concurrent access to Status guarded by mutex") {
    romm::Status st;
    constexpr int kItems = 500;
    // Catch2 assertions are not thread-safe: threads only count violations and the
    // main thread asserts after joining, which also keeps the assertion count fixed.
    std::atomic<int> outOfRange{0};

    std::thread writer([&]() {
        for (int i = 0; i < kItems; ++i) {
            std::lock_guard<std::mutex> lock(st.mutex);
            romm::Game g;
            g.id = std::to_string(i);
            g.title = "Game " + std::to_string(i);
            g.sizeBytes = static_cast<uint64_t>(i * 1024);
            st.downloadQueue.push_back(romm::QueueItem{g, romm::QueueState::Pending, ""});
            st.selectedQueueIndex = static_cast<int>(st.downloadQueue.size()) - 1;
        }
    });

    std::thread reader([&]() {
        for (int j = 0; j < kItems; ++j) {
            std::vector<romm::QueueItem> snap;
            int sel = 0;
            {
                std::lock_guard<std::mutex> lock(st.mutex);
                snap = st.downloadQueue;
                sel = st.selectedQueueIndex;
            }
            if (!snap.empty() && (sel < 0 || sel >= static_cast<int>(snap.size()))) {
                outOfRange.fetch_add(1);
            }
        }
    });

    writer.join();
    reader.join();

    REQUIRE(outOfRange.load() == 0);
    std::lock_guard<std::mutex> lock(st.mutex);
    REQUIRE(st.downloadQueue.size() == static_cast<size_t>(kItems));
    REQUIRE(st.selectedQueueIndex == kItems - 1);
}
