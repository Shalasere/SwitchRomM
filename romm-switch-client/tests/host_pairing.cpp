// Opt-in production pairing harness: no account password and no token output.
#include "romm/account.hpp"
#include "romm/api.hpp"
#include <chrono>
#include <iostream>
#include <thread>

int main(int argc, char** argv) {
    if (argc < 3 || argc > 4) {
        return 2;
    }
    romm::AccountController account(argv[2]);
    auto now = [] {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    };
    const bool pendingOnly = argc == 4 && std::string(argv[3]) == "--pending-only";
    account.begin(argv[1], now());
    auto deadline = now() + 20000;
    bool shown = false;
    while (now() < deadline) {
        account.tick(now());
        auto view = account.snapshot();
        if (view.phase == romm::AccountSnapshot::Phase::Waiting && !shown) {
            std::cout << "Verification: " << view.qrUrl << '\n' << std::flush;
            shown = true;
        }
        if (auto credential = account.takeCredential()) {
            romm::Config cfg;
            cfg.serverUrl = credential->serverUrl;
            cfg.apiToken = credential->accessToken;
            std::vector<romm::Platform> platforms;
            std::string error;
            if (!romm::fetchPlatformList(cfg, platforms, error)) {
                std::cerr << "Paired token cannot list platforms\n";
                return 3;
            }
            romm::AccountController restored(argv[2]);
            romm::Config saved;
            saved.serverUrl = argv[1];
            if (!restored.restore(saved, error) || saved.apiToken != cfg.apiToken) {
                std::cerr << "Saved login did not restore\n";
                return 4;
            }
            std::cout << "PASS paired token: " << platforms.size() << " platforms; persistence/restore verified\n";
            return 0;
        }
        if (view.phase == romm::AccountSnapshot::Phase::Error || view.phase == romm::AccountSnapshot::Phase::Denied ||
            view.phase == romm::AccountSnapshot::Phase::Expired) {
            std::cerr << view.message << '\n';
            return 5;
        }
        if (pendingOnly && shown && now() + 5000 >= deadline) {
            account.cancel();
            std::cout << "PASS initialization and pending polling; cancelled without approval\n";
            return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::cerr << "Timed out waiting for approval\n";
    return 6;
}
