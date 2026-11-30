#include "romm/text.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/views.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace romm::ui {

namespace {

constexpr int kBarWidth = 640;
constexpr int kBarHeight = 40;
constexpr int kFillWidth = 600; // the fill stops short of the outline at 100%
constexpr int kDotFrames = 20;  // frames per step of the "Connecting..." animation
constexpr const char* kWaitingForNetwork = "Waiting for Wi-Fi; the download will resume.";

float fraction(uint64_t done, uint64_t total) {
    if (total == 0) {
        return 0.0f;
    }
    return std::clamp(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f);
}

std::string speedSuffix(double mbps) {
    if (mbps <= 0.1) {
        return std::string();
    }
    std::ostringstream oss;
    oss << "  @ " << std::fixed << std::setprecision(1) << mbps << " MB/s";
    return oss.str();
}

// The run is over with a verdict: everything downloaded, or something failed. Decided from the
// run's state rather than byte counts, which are zero when every item failed before any data.
bool runEnded(const ScreenSnapshot& snap) {
    const DownloadProgress& d = snap.download;
    if (d.running || snap.queueCount > 0) {
        return false;
    }
    return d.completed || d.failed || (d.totalBytes > 0 && d.totalDone >= d.totalBytes);
}

std::string currentItemTitle(const ScreenSnapshot& snap) {
    const DownloadProgress& d = snap.download;
    std::string title = "Downloading " + d.title;
    if (d.fileCount > 1) {
        const size_t fileNumber = std::clamp<size_t>(d.fileIndex + 1, 1, d.fileCount);
        title += "  (" + std::to_string(fileNumber) + "/" + std::to_string(d.fileCount) + ")";
    }
    return title;
}

void drawProgress(const FrameContext& frame) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    const DownloadProgress& d = snap.download;
    const uint64_t totalBytes = d.totalBytes;
    const uint64_t totalDone = d.totalDone;
    const uint64_t currentBytes = d.fileBytes;
    const uint64_t currentDone = d.fileDone;
    const SDL_Rect outline{(kScreenWidth - kBarWidth) / 2, kScreenHeight / 2 - 20, kBarWidth, kBarHeight};

    const bool allDone = runEnded(snap);
    if (allDone && d.failed) {
        drawText(renderer, outline.x, outline.y - 28, "Downloads finished with failures", kWhite);
        drawText(renderer, outline.x, outline.y + 50, d.error, kErrorColor);
        return;
    }
    if (allDone) {
        drawText(renderer, outline.x, outline.y - 28, "Downloads complete", kWhite);
        drawText(renderer, outline.x, outline.y + 50, "All files finalized. Press B to return.", kWhite);
        return;
    }

    const float overall = fraction(totalDone, totalBytes);
    fillRect(renderer, SDL_Rect{outline.x, outline.y, static_cast<int>(overall * kFillWidth), kBarHeight},
             SDL_Color{180, 220, 80, 255});
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderDrawRect(renderer, &outline);

    drawText(renderer, outline.x, outline.y - 28, currentItemTitle(snap), kWhite);
    if (currentBytes > 0) {
        const int currentPercent = static_cast<int>(fraction(currentDone, currentBytes) * 100.0f);
        drawText(renderer, outline.x, outline.y + 50,
                 "Current  " + std::to_string(currentPercent) + "% (" + humanSize(currentDone) + " / " +
                     humanSize(currentBytes) + ")",
                 kWhite);
    }
    drawText(renderer, outline.x, outline.y + 80,
             "Overall  " + std::to_string(static_cast<int>(overall * 100.0f)) + "% (" + humanSize(totalDone) + " / " +
                 humanSize(totalBytes) + ")" + speedSuffix(d.speedMBps),
             kWhite);
    if (totalDone == 0) {
        static const char* const kDots[] = {"", ".", "..", "..."};
        const int phase = (frame.state.frameCounter / kDotFrames) % 4;
        drawText(renderer, outline.x, outline.y + 110, std::string("Connecting") + kDots[phase] + " waiting for data",
                 kHintColor);
    }
    if (d.waitingForNetwork) {
        drawText(renderer, outline.x, outline.y + 140, kWaitingForNetwork, kHintColor);
    }
    if (d.failed) {
        drawText(renderer, outline.x, outline.y + 110, "Failed: " + d.error, kErrorColor);
    }
}

// Before the first byte arrives the total size may be unknown, so show what is happening instead.
void drawWaitingForData(const FrameContext& frame) {
    const ScreenSnapshot& snap = frame.snap;
    const int x = kScreenWidth / 2 - 120;
    const int y = kScreenHeight / 2;
    const DownloadProgress& d = snap.download;
    const bool resuming = d.fileDone > 0;
    drawText(frame.renderer, x, y - 40, resuming ? "Resuming download..." : "Connecting...", kWhite);
    drawText(frame.renderer, x, y,
             resuming ? ("Already have " + humanSize(d.fileDone) + " on disk") : "Waiting for data...", kWhite);
    if (d.waitingForNetwork) {
        drawText(frame.renderer, x, y + 60, kWaitingForNetwork, kHintColor);
    }
    if (d.failed) {
        drawText(frame.renderer, x, y + 30, "Failed: " + d.error, kErrorColor);
    }
}

} // namespace

void drawDownloadingView(const FrameContext& frame, ViewChrome& chrome) {
    chrome.header = "DOWNLOADING";
    chrome.controls = frame.snap.burnInMode ? "R=burn-in off B=back Plus=exit" : "R=burn-in B=back Plus=exit";
    if (frame.snap.download.totalBytes > 0 || runEnded(frame.snap)) {
        drawProgress(frame);
    } else {
        drawWaitingForData(frame);
    }
}

namespace {

// Glyph metrics at the burn-in scale, matching drawText so the box never clips its text.
constexpr int kBurnInScale = 3;
constexpr int kBurnInAdvance = glyphAdvance(kBurnInScale);
constexpr int kBurnInInset = textInset(kBurnInScale);
constexpr int kBurnInCharHeight = kGlyphHeight * kBurnInScale;
constexpr int kBoxPadLeft = 10;
constexpr int kBoxPadRight = 14;
constexpr int kBoxPadY = 10;
constexpr int kBoxLineGap = kBurnInScale * 3;
constexpr int kBoxMinWidth = 120;
constexpr int kBoxMinHeight = 44;
constexpr float kMaxFrameStepSec = 0.25f; // avoid a big jump after a hitch

// Cut text so the box stays narrower than the screen (with a small outer margin).
std::string fitBurnInLine(const std::string& text) {
    constexpr int kMaxBoxWidth = kScreenWidth - 40;
    constexpr int kMaxTextWidth = kMaxBoxWidth - (kBoxPadLeft + kBoxPadRight);
    constexpr int kMaxGlyphs = (kMaxTextWidth - kBurnInInset) / kBurnInAdvance;
    if (static_cast<int>(text.size()) <= kMaxGlyphs) {
        return text;
    }
    return text.substr(0, static_cast<size_t>(kMaxGlyphs - 3)) + "...";
}

int burnInTextWidth(const std::string& text) {
    return kBurnInInset + static_cast<int>(text.size()) * kBurnInAdvance;
}

// Advance the box and bounce it off the screen edges.
void moveBox(BurnInBox& box, int width, int height) {
    const Uint32 nowMs = SDL_GetTicks();
    if (!box.started) {
        box.started = true;
        box.lastMs = nowMs;
    }
    float dt = (nowMs > box.lastMs) ? static_cast<float>(nowMs - box.lastMs) / 1000.0f : 0.0f;
    box.lastMs = nowMs;
    dt = std::min(dt, kMaxFrameStepSec);

    box.x += box.velocityX * dt;
    box.y += box.velocityY * dt;
    if (box.x < 0) {
        box.x = 0;
        box.velocityX = std::fabs(box.velocityX);
    }
    if (box.y < 0) {
        box.y = 0;
        box.velocityY = std::fabs(box.velocityY);
    }
    if (box.x + width > kScreenWidth) {
        box.x = static_cast<float>(kScreenWidth - width);
        box.velocityX = -std::fabs(box.velocityX);
    }
    if (box.y + height > kScreenHeight) {
        box.y = static_cast<float>(kScreenHeight - height);
        box.velocityY = -std::fabs(box.velocityY);
    }
}

} // namespace

void drawBurnInScreen(const FrameContext& frame) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    const DownloadProgress& d = snap.download;
    const uint64_t totalBytes = d.totalBytes;
    const uint64_t totalDone = d.totalDone;
    const bool finished = runEnded(snap);
    const bool empty = !d.running && snap.queueCount == 0 && !finished;

    std::string title;
    std::string progress;
    SDL_Color fill{18, 18, 18, 255};
    SDL_Color border{245, 245, 245, 255};
    if (finished && d.failed) {
        title = "Finished With Failures";
        fill = {64, 14, 14, 255};
        border = {255, 110, 110, 255};
    } else if (finished) {
        title = "All Items Finished!";
        fill = {18, 56, 22, 255};
        border = {90, 245, 120, 255};
    } else if (empty) {
        title = "Queue Empty";
        fill = {64, 14, 14, 255};
        border = {255, 110, 110, 255};
    } else {
        if (!d.title.empty()) {
            title = foldUtf8ToAscii(d.title, true);
        } else {
            title = d.running ? "Downloading" : "Preparing...";
        }
        const int percent = static_cast<int>(fraction(totalDone, totalBytes) * 100.0f);
        progress = totalBytes > 0 ? ("Progress " + std::to_string(percent) + "%") : "Connecting...";
    }
    title = fitBurnInLine(title);
    if (!progress.empty()) {
        progress = fitBurnInLine(progress);
    }

    const int progressWidth = progress.empty() ? 0 : burnInTextWidth(progress);
    const int textWidth = std::max(burnInTextWidth(title), progressWidth);
    const int width = std::max(kBoxMinWidth, kBoxPadLeft + textWidth + kBoxPadRight);
    const int textHeight = progress.empty() ? kBurnInCharHeight : kBurnInCharHeight * 2 + kBoxLineGap;
    const int height = std::max(kBoxMinHeight, textHeight + kBoxPadY * 2);
    moveBox(frame.state.burnIn, width, height);

    const SDL_Rect box{static_cast<int>(frame.state.burnIn.x), static_cast<int>(frame.state.burnIn.y), width, height};
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    fillRect(renderer, box, fill);
    SDL_SetRenderDrawColor(renderer, border.r, border.g, border.b, border.a);
    SDL_RenderDrawRect(renderer, &box);
    const SDL_Color textColor{245, 245, 245, 255};
    drawText(renderer, box.x + kBoxPadLeft, box.y + kBoxPadY, title, textColor, kBurnInScale);
    if (!progress.empty()) {
        drawText(renderer, box.x + (width - progressWidth) / 2, box.y + kBoxPadY + kBurnInCharHeight + kBoxLineGap,
                 progress, textColor, kBurnInScale);
    }
}

} // namespace romm::ui
