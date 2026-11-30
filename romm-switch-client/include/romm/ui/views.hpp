#pragma once

// Shared pieces for the per-view drawers in source/ui/*_view.cpp. Only the renderer uses this
// header; the rest of the app talks to ui/render.hpp.

#include "romm/account_model.hpp"
#include "romm/config.hpp"
#include "romm/download_manager.hpp"
#include "romm/errors.hpp"
#include "romm/status.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/render.hpp"

#include <SDL2/SDL.h>
#include <optional>
#include <string>
#include <vector>

namespace romm::ui {

constexpr int kHeaderHeight = 52;
constexpr int kFooterHeight = 48;
constexpr int kTextMargin = 32;      // left edge of header and footer text
constexpr int kBarTextY = 14;        // header text baseline offset inside the header bar
constexpr int kFooterTextInset = 36; // footer text sits this far above the bottom edge
constexpr size_t kMaxListRows = 18;  // rows of the ROM and queue lists that fit between the bars

constexpr SDL_Color kWhite{255, 255, 255, 255};
constexpr SDL_Color kHintColor{200, 220, 255, 255};
constexpr SDL_Color kErrorColor{255, 80, 80, 255};
constexpr SDL_Color kFailureColor{255, 160, 160, 255};

// The Status and download fields one frame needs, copied once per frame (the downloads under their
// manager's lock) so drawing works from one consistent copy.
// Long lists are copied only for the rows on screen.
struct ScreenSnapshot {
    Status::View view{Status::View::PLATFORMS};
    std::vector<Platform> platforms;
    std::vector<Game> romsVisible;
    size_t romsStart{0};
    size_t romsCount{0};
    uint64_t romsRevision{0};
    std::vector<QueueItem> queueVisible;
    size_t queueStart{0};
    size_t queueCount{0};
    uint64_t queueTotalBytes{0};
    uint64_t historyCount{0};
    int selectedPlatformIndex{0};
    int selectedRomIndex{0};
    int selectedQueueIndex{0};
    int selectedSettingIndex{0};
    std::string settingsMessage;
    bool saveSyncInFlight{false};
    std::vector<std::string> saveSyncLines;
    std::optional<SaveConflictPrompt> saveSyncConflict;
    int saveSyncChoice{0};
    std::string currentPlatformName;
    std::string romSearchQuery;
    RomFilter romFilter{RomFilter::All};
    RomSort romSort{RomSort::TitleAsc};
    bool appletMode{false};
    DownloadProgress download;
    uint64_t failedHistoryCount{0};
    std::vector<QueueItem> recentFailed;
    bool netBusy{false};
    uint32_t netBusySinceMs{0};
    std::string lastError;
    ErrorInfo lastErrorInfo{};
    bool queueReorderActive{false};
    bool burnInMode{false};
    bool diagnosticsServerReachableKnown{false};
    bool diagnosticsServerReachable{false};
    bool diagnosticsProbeInFlight{false};
    std::string diagnosticsLastProbeDetail;
    bool updateCheckInFlight{false};
    bool updateChecked{false};
    bool updateAvailable{false};
    std::string updateLatestTag;
    std::string updateLatestName;
    std::string updateLatestPublishedAt;
    std::string updateAssetName;
    uint64_t updateAssetSizeBytes{0};
    bool updateDownloadInFlight{false};
    bool updateDownloaded{false};
    std::string updateStagedPath;
    std::string updateStatus;
    std::string updateError;
};

// Text for the header bar, footer hints and the ROM list's "Status:" field, filled in by a view.
struct ViewChrome {
    std::string header;
    std::string controls;
    std::optional<std::string> footerStatus;
};

struct FrameContext {
    SDL_Renderer* renderer;
    const ScreenSnapshot& snap;
    const Config& config;
    const AccountSnapshot& account;
    RenderState& state;
};

void fillRect(SDL_Renderer* renderer, const SDL_Rect& rect, SDL_Color color);

// Draw the translucent panel the info views (diagnostics, updater, error) put their text on.
SDL_Rect drawInfoPanel(SDL_Renderer* renderer, SDL_Color fill);

// Clamp a selection index into [0, count - 1] (0 when the list is empty).
int clampSelection(int index, size_t count);

// One drawer per view. Each draws the view body and fills in its header and footer text.
void drawPlatformsView(const FrameContext& frame, ViewChrome& chrome);
void drawRomListView(const FrameContext& frame, ViewChrome& chrome);
void drawDetailView(const FrameContext& frame, ViewChrome& chrome);
void drawQueueView(const FrameContext& frame, ViewChrome& chrome);
void drawDownloadingView(const FrameContext& frame, ViewChrome& chrome);
void drawDiagnosticsView(const FrameContext& frame, ViewChrome& chrome);
void drawUpdaterView(const FrameContext& frame, ViewChrome& chrome);
void drawErrorView(const FrameContext& frame, ViewChrome& chrome);
void drawAccountView(const FrameContext& frame, ViewChrome& chrome);
void drawSettingsView(const FrameContext& frame, ViewChrome& chrome);
void drawSaveSyncView(const FrameContext& frame, ViewChrome& chrome);

// On-screen text naming the A or B button, with the two names exchanged when "Swap A and B" is on.
std::string buttonText(const FrameContext& frame, const std::string& text);

// Burn-in mode replaces the whole DOWNLOADING screen with a box bouncing on black.
void drawBurnInScreen(const FrameContext& frame);

} // namespace romm::ui
