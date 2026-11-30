#include "romm/account_model.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

#include "qrcodegen.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

namespace romm::ui {

namespace {

constexpr SDL_Color kAccountWhite{240, 245, 255, 255};
constexpr SDL_Color kAccountMuted{180, 205, 230, 255};
constexpr int kLeft = 64;
constexpr int kQrLeft = 866; // the QR code sits to the right of the pairing text
constexpr int kMessageTop = 574;
constexpr size_t kMaxMessageLines = 2;

// The verification URL as a QR code. Encoding is cached: the countdown redraws every frame.
void drawQrCode(SDL_Renderer* renderer, const std::string& url) {
    static std::string cachedUrl;
    static std::array<uint8_t, qrcodegen_BUFFER_LEN_MAX> qr{}, scratch{};
    static bool encoded = false;
    if (cachedUrl != url) {
        cachedUrl = url;
        encoded = qrcodegen_encodeText(cachedUrl.c_str(), scratch.data(), qr.data(), qrcodegen_Ecc_MEDIUM,
                                       qrcodegen_VERSION_MIN, 12, qrcodegen_Mask_AUTO, true);
    }
    if (!encoded) {
        return;
    }
    const int modules = qrcodegen_getSize(qr.data());
    const int scale = std::max(1, 320 / (modules + 8));
    const SDL_Rect background{kQrLeft, 212, (modules + 8) * scale, (modules + 8) * scale};
    SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
    SDL_RenderFillRect(renderer, &background);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    for (int row = 0; row < modules; ++row) {
        for (int col = 0; col < modules; ++col) {
            if (qrcodegen_getModule(qr.data(), col, row)) {
                const SDL_Rect dot{background.x + (col + 4) * scale, background.y + (row + 4) * scale, scale, scale};
                SDL_RenderFillRect(renderer, &dot);
            }
        }
    }
}

} // namespace

void drawAccountView(const FrameContext& frame, ViewChrome& chrome) {
    chrome.header = "ACCOUNT";
    chrome.controls = "A=pair Y=enter code X=sign out L=server B=cancel/back Plus=exit";
    SDL_Renderer* renderer = frame.renderer;
    const AccountSnapshot& account = frame.account;
    const int fullWidth = kScreenWidth - kLeft * 2;

    drawText(renderer, kLeft, 104, "ROMM ACCOUNT", kAccountWhite, 3);
    drawText(renderer, kLeft, 154,
             account.serverUrl.empty() ? "No server configured" : fitText(account.serverUrl, fullWidth), kAccountMuted);
    int y = 210;
    if (account.phase == AccountSnapshot::Phase::Waiting) {
        drawText(renderer, kLeft, y, "Approve this Switch in RomM", kAccountWhite);
        y += 44;
        drawText(renderer, kLeft, y, account.userCode, kAccountWhite, 5);
        y += 68;
        drawQrCode(renderer, account.qrUrl);
        drawText(renderer, kLeft, y, "Open in your phone or computer browser:", kAccountMuted);
        y += 32;
        // Wrapped, never cut: every character of the URL is needed.
        for (const std::string& line : wrapText(account.verificationUrl, kQrLeft - kLeft - 32)) {
            drawText(renderer, kLeft, y, line, kAccountWhite);
            y += 25;
        }
        drawText(renderer, kLeft, y + 24, "Expires in " + std::to_string(account.secondsRemaining) + " seconds",
                 kAccountMuted);
    } else {
        drawText(renderer, kLeft, y, account.signedIn ? "Signed in" : "Not paired", kAccountWhite, 3);
        y += 58;
        drawText(renderer, kLeft, y, buttonText(frame, "A: Pair this Switch using browser approval"), kAccountWhite);
        y += 38;
        drawText(renderer, kLeft, y, "Y: Enter a token pairing code from RomM", kAccountWhite);
        y += 38;
        drawText(renderer, kLeft, y, "X: Sign out on this Switch   L: Edit server URL", kAccountWhite);
        y += 50;
        drawText(renderer, kLeft, y,
                 account.saveAccess ? "Pairing requests library access and save access (save sync is on)."
                                    : "Pairing requests read-only library access.",
                 kAccountMuted);
    }
    const auto lines = wrapText(account.message, fullWidth);
    y = kMessageTop;
    for (size_t i = 0; i < lines.size() && i < kMaxMessageLines; ++i) {
        drawText(renderer, kLeft, y, lines[i], kAccountWhite);
        y += 24;
    }
}

} // namespace romm::ui
