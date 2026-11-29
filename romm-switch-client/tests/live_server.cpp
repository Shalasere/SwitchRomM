// Opt-in, read-only live-server checks. Run in a private directory containing
// sdmc:/config/romm_switch_client/config.json; never put real credentials in git.
#include "romm/api.hpp"
#include "romm/auth.hpp"
#include "romm/downloader.hpp"
#include "romm/http_common.hpp"
#include "romm/planner.hpp"
#include <chrono>
#include <iostream>
#include <thread>

int main() {
    romm::Config cfg;
    std::string err;
    if (!romm::loadConfig(cfg, err)) {
        std::cerr << "Config unavailable\n";
        return 1;
    }
    romm::Status platforms;
    if (!romm::fetchPlatforms(cfg, platforms, err)) {
        std::cerr << err << '\n';
        return 2;
    }
    std::cout << "PASS platforms: " << platforms.platforms.size() << '\n';
    romm::Game small;
    bool haveSmall = false;
    for (const auto& platform : platforms.platforms) {
        if (platform.slug != "gb" && platform.slug != "gba" && platform.slug != "switch" && platform.slug != "psx") {
            continue;
        }
        romm::GamesPage page;
        if (!romm::fetchGamesPageForPlatform(cfg, platform.id, 0, 3, page, err) || page.games.empty()) {
            std::cerr << "List failed for " << platform.slug << ": " << err << '\n';
            return 3;
        }
        auto game = page.games.front();
        if (!romm::enrichGameWithFiles(cfg, game, err) || game.files.empty()) {
            std::cerr << "Metadata failed: " << err << '\n';
            return 4;
        }
        auto bundle = romm::buildBundleFromGame(game, romm::defaultPlatformPrefs());
        if (bundle.files.empty()) {
            std::cerr << "No planned files\n";
            return 5;
        }
        const auto& file = bundle.files.front();
        std::vector<std::pair<std::string, std::string>> headers;
        auto auth = romm::authorizationForUrl(cfg, file.url);
        if (!auth.empty()) {
            headers.emplace_back("Authorization", auth);
        }
        romm::HttpRequestOptions opts;
        opts.timeoutSec = 15;
        romm::HttpTransaction head;
        if (!romm::httpRequestBuffered("HEAD", file.url, headers, opts, head, err) ||
            (head.parsed.statusCode != 200 && head.parsed.statusCode != 405) ||
            (head.parsed.statusCode == 200 && head.parsed.contentLength != file.sizeBytes)) {
            std::cerr << "HEAD failed for " << platform.slug << ": HTTP " << head.parsed.statusCode << ' ' << err
                      << '\n';
            return 6;
        }
        for (bool tail : {false, true}) {
            const uint64_t start = tail && file.sizeBytes > 64 ? file.sizeBytes - 64 : 0;
            const uint64_t end = std::min<uint64_t>(file.sizeBytes - 1, start + (tail ? 63 : 65535));
            auto rangeHeaders = headers;
            rangeHeaders.emplace_back("Range", "bytes=" + std::to_string(start) + "-" + std::to_string(end));
            romm::ParsedHttpResponse parsed;
            uint64_t received = 0;
            opts.maxBodyBytes = end - start + 1;
            auto validHeaders = [&]() {
                return parsed.statusCode == 206 && parsed.hasContentRange && parsed.contentRangeStart == start &&
                       parsed.contentRangeEnd == end && parsed.contentRangeTotal == file.sizeBytes;
            };
            bool ok = romm::httpRequestStreamed(
                "GET", file.url, rangeHeaders, opts, parsed,
                [&](const char*, size_t len) {
                    received += len;
                    return validHeaders() && received <= end - start + 1;
                },
                err);
            if (!ok || !validHeaders() || received != end - start + 1) {
                std::cerr << "Range failed for " << platform.slug << ": HTTP " << parsed.statusCode << ' ' << err
                          << '\n';
                return 7;
            }
        }
        if (platform.slug == "gb" && file.sizeBytes <= 256 * 1024 && bundle.files.size() == 1) {
            small = game;
            haveSmall = true;
        }
        std::cout << "PASS " << platform.slug << ": listing, metadata, planner, HEAD, first/tail ranges; "
                  << file.sizeBytes << " bytes, " << bundle.files.size() << " planned files; HEAD "
                  << head.parsed.statusCode << '\n';
    }
    if (!haveSmall) {
        std::cerr << "No small file selected for worker check\n";
        return 8;
    }
    romm::QueueItem item;
    item.game = small;
    item.bundle = romm::buildBundleFromGame(small, romm::defaultPlatformPrefs());
    romm::Status status;
    status.downloadQueue.push_back(item);
    romm::startDownloadWorker(status, cfg);
    bool done = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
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
    if (!done || status.lastDownloadFailed.load() || status.totalDownloadedBytes.load() != item.bundle.totalSize()) {
        std::cerr << "Worker check failed: " << status.lastDownloadError << '\n';
        return 9;
    }
    std::cout << "PASS real worker: downloaded and finalized " << item.bundle.totalSize() << " bytes; ROM id "
              << small.id << '\n';
}
