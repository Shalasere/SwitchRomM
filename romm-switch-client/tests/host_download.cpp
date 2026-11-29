// Exercises production metadata, planner, HTTP transport and worker against a local fixture.
#include "romm/api.hpp"
#include "romm/downloader.hpp"
#include "romm/planner.hpp"
#include <chrono>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    if (argc != 5) {
        return 2;
    }
    romm::Config cfg;
    cfg.serverUrl = argv[1];
    cfg.downloadDir = argv[2];
    cfg.apiToken = "fixture-token";
    cfg.httpTimeoutSeconds = 3;
    if (std::string(argv[3]) == "basic") {
        cfg.apiToken.clear();
        cfg.username = "user";
        cfg.password = "pass";
    }
    romm::Game game;
    game.id = "13";
    game.title = "Fixture";
    game.platformSlug = "test";
    std::string err;
    if (!romm::enrichGameWithFiles(cfg, game, err)) {
        std::cerr << err << '\n';
        return 3;
    }
    auto prefs = romm::defaultPlatformPrefs();
    prefs.defaultMode = "all_files";
    romm::QueueItem item;
    item.game = game;
    item.bundle = romm::buildBundleFromGame(game, prefs);
    romm::Status status;
    status.downloadQueue.push_back(item);
    romm::startDownloadWorker(status, cfg);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    bool done = false;
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard<std::mutex> lock(status.mutex);
            done = !status.downloadHistory.empty();
        }
        if (done && !status.downloadWorkerRunning.load()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    romm::stopDownloadWorker();
    std::lock_guard<std::mutex> lock(status.mutex);
    if (!done) {
        std::cerr << "Worker timed out\n";
        return 4;
    }
    const bool failed = status.lastDownloadFailed.load();
    const bool expectFailure = std::string(argv[3]) == "failure";
    std::cout << status.lastDownloadError << '\n';
    if (failed != expectFailure) {
        return 5;
    }
    if (expectFailure && status.lastDownloadError.find(argv[4]) == std::string::npos) {
        return 6;
    }
    if (!expectFailure && status.downloadHistory.back().state != romm::QueueState::Completed) {
        return 7;
    }
    if (!expectFailure && status.totalDownloadedBytes.load() != item.bundle.totalSize()) {
        std::cerr << "Incorrect total downloaded: " << status.totalDownloadedBytes.load() << " expected "
                  << item.bundle.totalSize() << '\n';
        return 8;
    }
    return 0;
}
