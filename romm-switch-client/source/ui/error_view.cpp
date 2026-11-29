#include "romm/ui/bitmap_font.hpp"
#include "romm/paths.hpp"
#include "romm/ui/views.hpp"

#include <cctype>

namespace romm::ui {

namespace {

constexpr size_t kWrapColumns = 78;
constexpr size_t kMaxDetailLines = 12;
constexpr int kDetailLineHeight = 22;
constexpr SDL_Color kDetailColor{255, 200, 200, 255};

// Append `word` to `lines`, splitting it into column-sized pieces when it is longer than a line.
// The last piece is left in `current` so following words can join it.
void startLineWithWord(std::string word, size_t columns, std::vector<std::string>& lines, std::string& current) {
    while (word.size() > columns) {
        lines.push_back(word.substr(0, columns));
        word.erase(0, columns);
    }
    current = word;
}

// Greedy word wrap that keeps explicit newlines and collapses runs of other whitespace.
std::vector<std::string> wrapWords(const std::string& text, size_t columns) {
    std::vector<std::string> lines;
    std::string current;
    auto flush = [&]() {
        if (!current.empty()) {
            lines.push_back(current);
        }
        current.clear();
    };
    auto isBlank = [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
    };

    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            flush();
            ++i;
            continue;
        }
        if (isBlank(text[i])) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < text.size() && text[end] != '\n' && !isBlank(text[end])) {
            ++end;
        }
        std::string word = text.substr(i, end - i);
        i = end;

        if (current.empty()) {
            startLineWithWord(std::move(word), columns, lines, current);
        } else if (current.size() + 1 + word.size() <= columns) {
            current += ' ' + word;
        } else {
            flush();
            startLineWithWord(std::move(word), columns, lines, current);
        }
    }
    flush();
    return lines;
}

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
    const auto lines = wrapWords(snap.lastError.empty() ? "Unknown error." : snap.lastError, kWrapColumns);
    int y = panel.y + 92;
    for (size_t i = 0; i < lines.size() && i < kMaxDetailLines; ++i) {
        drawText(renderer, x, y, lines[i], kDetailColor);
        y += kDetailLineHeight;
    }

    const int hintY = panel.y + panel.h - 78;
    drawText(renderer, x, hintY, std::string("Check log: ") + kLogPath, kWhite);
    drawText(renderer, x, hintY + 26, "Press B or Plus to exit.", kWhite);
}

} // namespace romm::ui
