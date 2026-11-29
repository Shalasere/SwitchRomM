#pragma once

#include "romm/account_model.hpp"
#include "romm/config.hpp"
#include "romm/status.hpp"
#include "romm/ui/cover_cache.hpp"

#include <SDL2/SDL.h>
#include <chrono>
#include <ctime>
#include <string>
#include <unordered_map>

namespace romm::ui {

constexpr int kScreenWidth = 1280;
constexpr int kScreenHeight = 720;

// Download state per ROM id for the list badges. Rebuilding it means copying the whole queue
// and history, so it is only refreshed when either revision changes.
struct QueueStateIndex {
    std::unordered_map<std::string, QueueState> byGameId;
    uint64_t queueRevision{0};
    uint64_t historyRevision{0};
};

// Checking whether a ROM is already on the SD card touches the filesystem, so results for the
// visible rows are kept for a few seconds and dropped when the list itself changes.
struct CompletedOnDiskCache {
    struct Entry {
        bool completed{false};
        std::chrono::steady_clock::time_point checkedAt{};
    };

    std::unordered_map<std::string, Entry> byKey;
    uint64_t romsRevision{0};
};

// Bouncing box shown on the DOWNLOADING screen in burn-in mode.
struct BurnInBox {
    bool started{false};
    float x{120.0f};
    float y{120.0f};
    float velocityX{210.0f}; // pixels per second
    float velocityY{165.0f};
    Uint32 lastMs{0};
};

// Everything the renderer keeps from one frame to the next.
struct RenderState {
    CoverCache covers;
    QueueStateIndex queueStates;
    CompletedOnDiskCache completedOnDisk;
    BurnInBox burnIn;

    // Clock and battery text for the header, refreshed once per second.
    time_t clockSecond{0};
    std::string clockText;

    // Debug logging: after navigation, log what is rendered for a few frames.
    int viewTraceFrames{0};
    int romListTraceFrames{0};
    Status::View lastLoggedView{Status::View::ERROR};
    std::string lastLoggedControls;
    int frameCounter{0};

    void traceNextFrames(int frames) { viewTraceFrames = frames; }
};

// Draw one full frame of the current view and present it.
void renderFrame(SDL_Renderer* renderer, const Status& status, const Config& config, const AccountSnapshot& account,
                 RenderState& state);

// Upper-case view name used in logs ("PLATFORMS", "ROMS", ...).
const char* viewName(Status::View view);

} // namespace romm::ui
