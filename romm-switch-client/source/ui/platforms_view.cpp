#include "romm/ui/bitmap_font.hpp"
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
            chrome.header += "  RomM Platform: " + fitText(serverName, 16);
        }
    }
    chrome.controls = "A=open Y=queue Minus=account R=diagnostics L=updater Plus=exit D-Pad=scroll";

    const int panelHeight = std::max(kMinPanelHeight, static_cast<int>(snap.platforms.size()) * kRowHeight + 32);
    fillRect(frame.renderer, SDL_Rect{48, 60, 560, panelHeight}, SDL_Color{24, 70, 140, 180});
    for (size_t i = 0; i < snap.platforms.size(); ++i) {
        const SDL_Rect row{64, 72 + static_cast<int>(i) * kRowHeight, 520, 24};
        const bool isSelected = static_cast<int>(i) == selected;
        fillRect(frame.renderer, row, isSelected ? SDL_Color{70, 140, 240, 255} : SDL_Color{40, 70, 120, 200});
        drawText(frame.renderer, row.x + 14, row.y + 6, fitText(snap.platforms[i].name, 40), kWhite);
    }
}

} // namespace romm::ui
