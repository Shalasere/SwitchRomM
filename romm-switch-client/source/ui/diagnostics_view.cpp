#include "romm/filesystem.hpp"
#include "romm/text.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/views.hpp"

namespace romm::ui {

namespace {

constexpr int kLineHeight = 24;
constexpr int kSectionTitleHeight = 26;
constexpr int kSectionGap = 6; // extra space after the last line of a section

std::string serverReachability(const ScreenSnapshot& snap) {
    if (snap.diagnosticsProbeInFlight) {
        return "Checking...";
    }
    if (snap.diagnosticsServerReachableKnown) {
        return snap.diagnosticsServerReachable ? "Reachable" : "Unreachable";
    }
    return "Unknown";
}

// Draws titled sections of text lines down the panel.
class SectionWriter {
public:
    SectionWriter(SDL_Renderer* renderer, const SDL_Rect& panel)
        : renderer_(renderer), x_(panel.x + 16), y_(panel.y + 18) {}

    void title(const std::string& text) {
        drawText(renderer_, x_, y_, text, kWhite);
        y_ += kSectionTitleHeight;
    }

    void line(const std::string& text) {
        drawText(renderer_, x_, y_, text, SDL_Color{210, 240, 220, 255});
        y_ += kLineHeight;
    }

    void endSection() { y_ += kSectionGap; }

private:
    SDL_Renderer* renderer_;
    int x_;
    int y_;
};

} // namespace

void drawDiagnosticsView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    const Config& config = frame.config;
    chrome.header = "DIAGNOSTICS";
    chrome.controls = "A=export summary B=back R=refresh Plus=exit";

    const SDL_Rect panel = drawInfoPanel(frame.renderer, SDL_Color{10, 60, 28, 220});
    SectionWriter out(frame.renderer, panel);

    out.title("Config");
    out.line("Server: " + fitText(config.serverUrl, 58));
    out.line("DownloadDir: " + fitText(config.downloadDir, 50));
    out.line("Timeout: " + std::to_string(config.httpTimeoutSeconds) +
             "s  FAT32: " + std::string(config.fat32Safe ? "true" : "false") + "  Log: " + config.logLevel);
    out.endSection();

    out.title("Health");
    out.line("Server: " + serverReachability(snap));
    out.line(snap.diagnosticsLastProbeDetail.empty() ? "Probe: (none yet)"
                                                     : "Probe: " + fitText(snap.diagnosticsLastProbeDetail, 62));
    out.line("SD Free: " + humanSize(getFreeSpace(config.downloadDir)));
    out.endSection();

    out.title("Queue");
    out.line("Active: " + std::to_string(snap.queueCount) + "  History: " + std::to_string(snap.historyCount) +
             "  Downloading: " + std::string(snap.downloadWorkerRunning ? "yes" : "no"));
    out.endSection();

    out.title("Last Error");
    out.line(std::string(errorCategoryLabel(snap.lastErrorInfo.category)) + " / " +
             errorCodeLabel(snap.lastErrorInfo.code));
    out.line(fitText(snap.lastError.empty() ? "(none)" : snap.lastError, 64));

    drawText(frame.renderer, panel.x + 16, panel.y + panel.h - 52, "A=export summary to log  B=back  R=refresh probe",
             kWhite);
}

} // namespace romm::ui
