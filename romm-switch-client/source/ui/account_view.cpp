#include "romm/account_screen.hpp"
#include "romm/ui/bitmap_font.hpp"
#include "romm/ui/views.hpp"

namespace romm::ui {

void drawAccountView(const FrameContext& frame, ViewChrome& chrome) {
    chrome.header = "ACCOUNT";
    chrome.controls = "A=pair Y=enter code X=sign out L=server B=cancel/back Plus=exit";
    SDL_Renderer* renderer = frame.renderer;
    drawAccountScreen(renderer, frame.account,
                      [renderer](int x, int y, const std::string& text, SDL_Color color, int scale) {
                          drawText(renderer, x, y, text, color, scale);
                      });
}

} // namespace romm::ui
