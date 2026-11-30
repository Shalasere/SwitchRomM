#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

namespace romm::ui {

namespace {

constexpr int kLeft = 64;
constexpr int kLineHeight = 28;
constexpr SDL_Color kChoiceColor{255, 230, 150, 255};

} // namespace

void drawSaveSyncView(const FrameContext& frame, ViewChrome& chrome) {
    SDL_Renderer* renderer = frame.renderer;
    const ScreenSnapshot& snap = frame.snap;
    chrome.header = "SAVE SYNC (experimental)";
    const int width = kScreenWidth - 2 * kLeft;
    int y = 80;
    if (snap.saveSyncConflict) {
        chrome.controls = "D-Pad=choose A=keep B=leave both Plus=exit";
        const SaveConflictPrompt& prompt = *snap.saveSyncConflict;
        drawText(renderer, kLeft, y, fitText(prompt.rom.title, width), kWhite, 3);
        y += 48;
        drawText(renderer, kLeft, y, "The console's save and RomM's differ. Which one should be kept?", kWhite);
        y += 40;
        drawText(renderer, kLeft, y, prompt.consoleLine, kHintColor);
        y += kLineHeight;
        drawText(renderer, kLeft, y, prompt.serverLine, kHintColor);
        y += 48;
        const char* options[] = {"Keep the console's save (send it to RomM)",
                                 "Keep RomM's save (back up and replace the console's)"};
        for (int i = 0; i < 2; ++i) {
            const SDL_Rect band{kLeft - 8, y - 8, width + 16, kLineHeight + 4};
            if (snap.saveSyncChoice == i) {
                fillRect(renderer, band, SDL_Color{50, 90, 160, 255});
            }
            drawText(renderer, kLeft, y, options[i], snap.saveSyncChoice == i ? kChoiceColor : kWhite);
            y += kLineHeight + 12;
        }
        return;
    }
    chrome.controls = snap.saveSyncInFlight ? "Plus=exit" : "B=back Plus=exit";
    // From the top (the summary comes first); what does not fit is in the log.
    const size_t maxLines = static_cast<size_t>((kScreenHeight - kFooterHeight - y - 16) / kLineHeight);
    const size_t total = snap.saveSyncLines.size();
    const size_t shown = total > maxLines ? maxLines - 1 : total;
    for (size_t i = 0; i < shown; ++i) {
        drawText(renderer, kLeft, y, fitText(snap.saveSyncLines[i], width), kWhite);
        y += kLineHeight;
    }
    if (shown < total) {
        drawText(renderer, kLeft, y, "...and " + std::to_string(total - shown) + " more in log.txt", kHintColor);
    }
}

} // namespace romm::ui
