#pragma once

#include <SDL2/SDL.h>

// Bringing the console's services, the SD card, romfs and SDL up and down around the app.
namespace romm {

// Sockets, nxlink/debug output, network, SD card, time, battery, and the log file.
void startSystemServices();
// The reverse, apart from the SD card: libnx unmounts it at exit, and unmounting while the log
// is open can destabilise hbmenu on return.
void stopSystemServices();

// Install an update downloaded in an earlier session before anything else uses the .nro.
void installStagedUpdate(int argc, char** argv);

// Mount romfs (bundled platform preferences). Returns whether it is mounted.
bool mountRomfs();

struct SdlVideo {
    SDL_Window* window{nullptr};
    SDL_Renderer* renderer{nullptr};
    SDL_GameController* pad{nullptr}; // nullptr if no controller could be opened
};

// Full-screen window, software renderer, the console's shared fonts and the first game controller. Returns false (with
// whatever did open left in `video` for closeSdlVideo) if the window or renderer fail.
bool openSdlVideo(SdlVideo& video);
void closeSdlVideo(SdlVideo& video);

// Pause (true) or restore (false) auto-sleep and screen dimming.
void setKeepAwake(bool keepAwake);

// True when launched from the album or another applet rather than over a game, which leaves
// homebrew much less memory. Logged once.
bool launchedAsApplet();

} // namespace romm
