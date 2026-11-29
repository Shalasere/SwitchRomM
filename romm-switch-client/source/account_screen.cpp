#include "romm/account_screen.hpp"
#include "qrcodegen.h"
#include <array>
#include <algorithm>

namespace romm {
void drawAccountScreen(SDL_Renderer* renderer, const AccountSnapshot& account, const TextPainter& text) {
    SDL_Color white{240, 245, 255, 255}, muted{180, 205, 230, 255};
    text(64, 104, "ROMM ACCOUNT", white, 3);
    text(64, 154, account.serverUrl.empty() ? "No server configured" : account.serverUrl.substr(0, 68), muted, 2);
    int y = 210;
    if (account.phase == AccountSnapshot::Phase::Waiting) {
        text(64, y, "Approve this Switch in RomM", white, 2);
        y += 44;
        text(64, y, account.userCode, white, 5);
        y += 68;
        // Cache QR encoding; poll/countdown updates should not regenerate it each frame.
        static std::string cachedUrl;
        static std::array<uint8_t, qrcodegen_BUFFER_LEN_MAX> qr{}, scratch{};
        static bool encoded = false;
        if (cachedUrl != account.qrUrl) {
            cachedUrl = account.qrUrl;
            encoded = qrcodegen_encodeText(cachedUrl.c_str(), scratch.data(), qr.data(), qrcodegen_Ecc_MEDIUM,
                                           qrcodegen_VERSION_MIN, 12, qrcodegen_Mask_AUTO, true);
        }
        if (encoded) {
            int modules = qrcodegen_getSize(qr.data());
            int scale = std::max(1, 320 / (modules + 8));
            SDL_Rect background{866, 212, (modules + 8) * scale, (modules + 8) * scale};
            SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
            SDL_RenderFillRect(renderer, &background);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            for (int row = 0; row < modules; ++row) {
                for (int col = 0; col < modules; ++col) {
                    if (!qrcodegen_getModule(qr.data(), col, row)) {
                        continue;
                    }
                    SDL_Rect dot{background.x + (col + 4) * scale, background.y + (row + 4) * scale, scale, scale};
                    SDL_RenderFillRect(renderer, &dot);
                }
            }
        }
        text(64, y, "Open in your phone or computer browser:", muted, 2);
        y += 32;
        // Wrap the URL without dropping characters, including long server names.
        for (size_t pos = 0; pos < account.verificationUrl.size(); pos += 45) {
            text(64, y, account.verificationUrl.substr(pos, 45), white, 2);
            y += 25;
        }
        text(64, y + 24, "Expires in " + std::to_string(account.secondsRemaining) + " seconds", muted, 2);
    } else {
        text(64, y, account.signedIn ? "Signed in" : "Not paired", white, 3);
        y += 58;
        text(64, y, "A: Pair this Switch using browser approval", white, 2);
        y += 38;
        text(64, y, "Y: Enter a token pairing code from RomM", white, 2);
        y += 38;
        text(64, y, "X: Sign out on this Switch   L: Edit server URL", white, 2);
        y += 50;
        text(64, y, "Pairing requests read-only library access.", muted, 2);
    }
    y = 574;
    for (size_t pos = 0; pos < account.message.size() && pos < 156; pos += 78) {
        text(64, y, account.message.substr(pos, 78), white, 2);
        y += 24;
    }
}
} // namespace romm
