#include "romm/text.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/views.hpp"
#include "romm/version.hpp"

namespace romm::ui {

namespace {

constexpr SDL_Color kDetailColor{220, 230, 255, 255};
constexpr SDL_Color kWarnColor{255, 210, 160, 255};
constexpr SDL_Color kGoodColor{190, 255, 210, 255};
constexpr SDL_Color kBadColor{255, 170, 170, 255};

std::string latestReleaseLine(const ScreenSnapshot& snap) {
    if (snap.updateCheckInFlight) {
        return "Latest: checking...";
    }
    if (!snap.updateChecked) {
        return "Latest: (not checked)";
    }
    std::string line = "Latest: " + (snap.updateLatestTag.empty() ? std::string("(unknown)") : snap.updateLatestTag);
    if (!snap.updateLatestPublishedAt.empty()) {
        line += "  " + fitText(snap.updateLatestPublishedAt, 20);
    }
    return line;
}

} // namespace

void drawUpdaterView(const FrameContext& frame, ViewChrome& chrome) {
    const ScreenSnapshot& snap = frame.snap;
    SDL_Renderer* renderer = frame.renderer;
    chrome.header = "UPDATER";
    chrome.controls = "A=check X=download B=back Plus=exit";

    const SDL_Rect panel = drawInfoPanel(renderer, SDL_Color{10, 12, 40, 230});
    const int x = panel.x + 16;
    int y = panel.y + 18;
    auto line = [&](const std::string& text, SDL_Color color, int advance = 24) {
        drawText(renderer, x, y, text, color);
        y += advance;
    };

    line("Update", kWhite, 26);
    line(std::string("Current: v") + appVersion(), kDetailColor);
    line(latestReleaseLine(snap), kDetailColor, 30);

    if (!snap.updateError.empty()) {
        line("Error: " + fitText(snap.updateError, 64), kBadColor, 26);
    } else if (!snap.updateStatus.empty()) {
        line("Status: " + fitText(snap.updateStatus, 64), kWarnColor, 26);
    }

    if (snap.updateChecked && snap.updateAvailable) {
        std::string available = "Update available.";
        if (!snap.updateLatestName.empty()) {
            available += "  " + fitText(snap.updateLatestName, 40);
        }
        line(available, kGoodColor);
        if (!snap.updateAssetName.empty()) {
            line("Asset: " + fitText(snap.updateAssetName, 42) + "  " + humanSize(snap.updateAssetSizeBytes),
                 kDetailColor);
        }
    } else if (snap.updateChecked) {
        line("You're up to date.", kGoodColor);
    }

    if (snap.updateDownloaded) {
        line("Update downloaded.", kGoodColor);
        if (!snap.updateStagedPath.empty()) {
            line("Staged: " + fitText(snap.updateStagedPath, 62), kDetailColor);
        }
        line("Restart the app to apply.", kWarnColor);
    } else if (snap.updateDownloadInFlight) {
        line("Downloading update...", kWarnColor);
    }

    drawText(renderer, x, panel.y + panel.h - 52, "A=check updates  X=download update  B=back  Plus=exit", kWhite);
}

} // namespace romm::ui
