#pragma once

// Shared pieces for the per-view drawers in source/ui/*_view.cpp. Only the renderer uses this
// header; the rest of the app talks to ui/render.hpp.

#include "romm/account_model.hpp"
#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/status.hpp"
#include "romm/ui/render.hpp"

#include <SDL2/SDL.h>
#include <optional>
#include <string>
#include <vector>

namespace romm::ui {

constexpr int kScreenWidth = 1280;
constexpr int kScreenHeight = 720;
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

// The Status fields one frame needs, copied under the status lock so drawing runs unlocked.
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
    uint64_t downloadQueueRevision{0};
    uint64_t downloadHistoryRevision{0};
    uint64_t historyCount{0};
    int selectedPlatformIndex{0};
    int selectedRomIndex{0};
    int selectedQueueIndex{0};
    std::string currentPlatformName;
    std::string romSearchQuery;
    RomFilter romFilter{RomFilter::All};
    RomSort romSort{RomSort::TitleAsc};
    bool downloadCompleted{false};
    bool downloadWorkerRunning{false};
    bool lastDownloadFailed{false};
    std::string lastDownloadError;
    std::string currentDownloadTitle;
    int currentDownloadIndex{0};
    int currentDownloadFileCount{0};
    uint64_t totalDownloadBytes{0};
    uint64_t totalDownloadedBytes{0};
    uint64_t currentDownloadSize{0};
    uint64_t currentDownloadedBytes{0};
    uint64_t failedHistoryCount{0};
    std::vector<QueueItem> recentFailed;
    bool netBusy{false};
    uint32_t netBusySinceMs{0};
    std::string lastError;
    ErrorInfo lastErrorInfo{};
    double lastSpeedMBps{0.0};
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

    // Bytes finished across the whole queue. The worker updates the per-file counter first, so
    // the larger of the two is the better estimate.
    uint64_t overallDownloadedBytes() const {
        return currentDownloadedBytes > totalDownloadedBytes ? currentDownloadedBytes : totalDownloadedBytes;
    }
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

// Fold to the font's ASCII and cut to `maxChars`, adding "..." when shortened.
std::string fitText(const std::string& text, size_t maxChars);

// Like fitText, but spaces count as half a character, which suits the proportional-looking
// spacing of long ROM titles.
std::string fitTextTight(const std::string& text, double maxUnits);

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

// Burn-in mode replaces the whole DOWNLOADING screen with a box bouncing on black.
void drawBurnInScreen(const FrameContext& frame);

} // namespace romm::ui
