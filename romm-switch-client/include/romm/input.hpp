#pragma once

#include <SDL2/SDL.h>

namespace romm {

enum class Action {
    None,
    Up,
    Down,
    Left,
    Right,
    Select,
    OpenSearch,
    OpenDiagnostics,
    OpenUpdater,
    OpenSettings,
    OpenQueue,
    Back,
    StartDownload,
    Quit
};

// `swapAB`: the Settings screen's "Swap A and B" (B confirms, A goes back).
Action translateEvent(const SDL_Event& e, bool swapAB = false);

} // namespace romm
