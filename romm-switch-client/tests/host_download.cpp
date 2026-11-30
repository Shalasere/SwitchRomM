// Exercises production metadata, planner, HTTP transport and worker against a local fixture.
#include "romm/api.hpp"
#include "romm/download_manager.hpp"
#include "romm/planner.hpp"
#include <chrono>
#include <filesystem>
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
    const auto statePath = std::filesystem::path(argv[2]) / "queue_state.json";
    romm::DownloadManager downloads(statePath.string());
    downloads.enqueue(item);
    if (!downloads.start(cfg)) {
        std::cerr << "Worker did not start\n";
        return 4;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (downloads.running() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (downloads.running()) {
        downloads.stop();
        std::cerr << "Worker timed out\n";
        return 4;
    }
    downloads.reapIfDone();
    const romm::DownloadProgress progress = downloads.progress();
    const auto states = downloads.statesById();
    const bool expectFailure = std::string(argv[3]) == "failure";
    std::cout << progress.error << '\n';
    if (progress.failed != expectFailure) {
        return 5;
    }
    if (expectFailure && progress.error.find(argv[4]) == std::string::npos) {
        return 6;
    }
    if (!expectFailure && (states.count(game.id) == 0 || states.at(game.id) != romm::QueueState::Completed)) {
        return 7;
    }
    if (!expectFailure && progress.totalDone != item.bundle.totalSize()) {
        std::cerr << "Incorrect total downloaded: " << progress.totalDone << " expected " << item.bundle.totalSize()
                  << '\n';
        return 8;
    }
    if (!expectFailure && progress.totalBytes != progress.totalDone) {
        std::cerr << "Totals disagree: " << progress.totalDone << " of " << progress.totalBytes << '\n';
        return 9;
    }
    return 0;
}
