#include "romm/settings.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

#include <algorithm>

namespace romm::ui {

namespace {

constexpr int kLeft = 64;
constexpr int kValueColumn = 560;
constexpr int kRowHeight = 30;
constexpr int kGroupGap = 12;
constexpr SDL_Color kGroupColor{150, 200, 255, 255};
constexpr SDL_Color kValueColor{255, 230, 150, 255};

} // namespace

void drawSettingsView(const FrameContext& frame, ViewChrome& chrome) {
    SDL_Renderer* renderer = frame.renderer;
    chrome.header = "SETTINGS";
    chrome.controls = "A=change D-Pad=choose B=back Plus=exit";

    const auto rows = settingRows(frame.config);
    const int selected = clampSelection(frame.snap.selectedSettingIndex, rows.size());
    int y = 80;
    std::string group;
    for (size_t i = 0; i < rows.size(); ++i) {
        const SettingRow& row = rows[i];
        if (row.group != group) {
            group = row.group;
            y += i == 0 ? 0 : kGroupGap;
            drawText(renderer, kLeft, y, group, kGroupColor);
            y += kRowHeight;
        }
        const SDL_Rect band{kLeft - 8, y - 8, kScreenWidth - 2 * (kLeft - 8), kRowHeight - 4};
        if (static_cast<int>(i) == selected) {
            fillRect(renderer, band, SDL_Color{50, 90, 160, 255});
        }
        drawText(renderer, kLeft + 16, y, row.label, kWhite);
        drawText(renderer, kValueColumn, y, fitText(row.value, kScreenWidth - kValueColumn - kLeft), kValueColor);
        y += kRowHeight;
    }

    // What the selected setting does, and what happened to the last change.
    // Below the last row; with every row shown that still leaves room above the footer.
    const int noteTop = std::max(y + 8, kScreenHeight - kFooterHeight - 90);
    const auto note = wrapText(rows[static_cast<size_t>(selected)].note, kScreenWidth - 2 * kLeft);
    for (size_t i = 0; i < note.size() && i < 2; ++i) {
        drawText(renderer, kLeft, noteTop + static_cast<int>(i) * 24, note[i], kHintColor);
    }
    if (!frame.snap.settingsMessage.empty()) {
        drawText(renderer, kLeft, noteTop + 54, fitText(frame.snap.settingsMessage, kScreenWidth - 2 * kLeft), kWhite);
    }
}

} // namespace romm::ui
