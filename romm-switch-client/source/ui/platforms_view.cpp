#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

#include <algorithm>

namespace romm::ui {

namespace {
constexpr int kRowHeight = 26;
constexpr int kMinPanelHeight = 120;
} // namespace

void drawPlatformsView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    const int selected = clampSelection(snap.selectedPlatformIndex, snap.platforms.size());

    chrome.header = "PLATFORMS  Count: " + std::to_string(snap.platforms.size());
    if (!snap.platforms.empty()) {
        const Platform& platform = snap.platforms[static_cast<size_t>(selected)];
        const std::string& serverName = !platform.slug.empty() ? platform.slug : platform.id;
        if (!serverName.empty()) {
            chrome.header += "  RomM Platform: " + fitText(serverName, 224);
        }
    }
    chrome.controls = "A=open Y=queue Minus=account R=diagnostics L=updater Plus=exit D-Pad=scroll";

    const int panelHeight = std::max(kMinPanelHeight, static_cast<int>(snap.platforms.size()) * kRowHeight + 32);
    fillRect(frame.renderer, SDL_Rect{48, 60, 560, panelHeight}, SDL_Color{24, 70, 140, 180});
    for (size_t i = 0; i < snap.platforms.size(); ++i) {
        const SDL_Rect row{64, 72 + static_cast<int>(i) * kRowHeight, 520, 24};
        const bool isSelected = static_cast<int>(i) == selected;
        fillRect(frame.renderer, row, isSelected ? SDL_Color{70, 140, 240, 255} : SDL_Color{40, 70, 120, 200});
        drawText(frame.renderer, row.x + 14, row.y + 6, fitText(snap.platforms[i].name, row.w - 28), kWhite);
    }
    if (snap.appletMode) {
        // The usual homebrew advice: applet mode (album launch) gets a fraction of the memory.
        constexpr SDL_Color kNoticeColor{255, 220, 120, 255};
        drawText(frame.renderer, 640, 78, "Applet mode: memory is limited.", kNoticeColor);
        drawText(frame.renderer, 640, 104, "For large downloads, launch from", kHintColor);
        drawText(frame.renderer, 640, 130, "a game while holding R instead.", kHintColor);
    }
}

} // namespace romm::ui
