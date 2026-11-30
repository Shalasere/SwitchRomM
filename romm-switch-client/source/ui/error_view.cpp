#include "romm/ui/font.hpp"
#include "romm/paths.hpp"
#include "romm/ui/views.hpp"

namespace romm::ui {

namespace {

constexpr size_t kMaxDetailLines = 12;
constexpr int kDetailLineHeight = 22;
constexpr SDL_Color kDetailColor{255, 200, 200, 255};

std::string errorTypeLine(const ErrorInfo& info) {
    std::string line = std::string("Type: ") + errorCategoryLabel(info.category) + " / " + errorCodeLabel(info.code);
    if (info.httpStatus > 0) {
        line += "  HTTP " + std::to_string(info.httpStatus);
    }
    line += info.retryable ? "  Retry: yes" : "  Retry: no";
    return line;
}

} // namespace

void drawErrorView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    chrome.header = "ERROR";
    chrome.controls = "Minus=account B=exit Plus=exit";

    const SDL_Rect panel = drawInfoPanel(renderer, SDL_Color{60, 0, 0, 220});
    const int x = panel.x + 16;
    const ErrorInfo& info = snap.lastErrorInfo;
    drawText(renderer, x, panel.y + 16, info.userMessage.empty() ? "Unexpected error." : info.userMessage, kWhite);
    drawText(renderer, x, panel.y + 38, errorTypeLine(info), kDetailColor);

    drawText(renderer, x, panel.y + 64, "Detail:", kWhite);
    const auto lines = wrapText(snap.lastError.empty() ? "Unknown error." : snap.lastError, panel.w - 32);
    int y = panel.y + 92;
    for (size_t i = 0; i < lines.size() && i < kMaxDetailLines; ++i) {
        drawText(renderer, x, y, lines[i], kDetailColor);
        y += kDetailLineHeight;
    }

    const int hintY = panel.y + panel.h - 78;
    drawText(renderer, x, hintY, std::string("Check log: ") + kLogPath, kWhite);
    drawText(renderer, x, hintY + 26, buttonText(frame, "Press B or Plus to exit."), kWhite);
}

} // namespace romm::ui
