#pragma once

#include "romm/input.hpp"

#include <SDL2/SDL.h>

// Turns controller actions into changes, depending on which view is showing.
namespace romm {

struct App;

// D-pad auto-repeat while a direction is held.
struct HeldScroll {
    int direction{0}; // -1 up, 1 down, 0 released
    Uint32 nextRepeatMs{0};
    int repeats{0};
};

// Handle queued SDL events until one of them changes the view, so the new view is drawn
// before further input is interpreted against it.
void handlePendingInput(App& app);

void handleAction(App& app, Action action);

// Repeat Up/Down while the D-pad is held, speeding up the longer it is held.
void repeatHeldScroll(App& app, SDL_GameController* pad);

} // namespace romm
