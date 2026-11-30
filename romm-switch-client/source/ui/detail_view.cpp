#include "romm/text.hpp"
#include "romm/ui/font.hpp"
#include "romm/ui/views.hpp"

namespace romm::ui {

namespace {

constexpr SDL_Color kCoverPlaceholder{90, 125, 180, 255};

void drawCoverPlaceholder(SDL_Renderer* renderer, const SDL_Rect& cover, const char* message) {
    fillRect(renderer, cover, kCoverPlaceholder);
    drawText(renderer, cover.x + 12, cover.y + cover.h / 2 - 8, message, kWhite);
}

// Box art if it is loaded; otherwise a placeholder, and the cover is requested in the background.
void drawCover(const FrameContext& frame, const Game& game, const SDL_Rect& cover) {
    if (game.coverUrl.empty()) {
        drawCoverPlaceholder(frame.renderer, cover, "No cover URL");
    } else if (SDL_Texture* texture = frame.state.covers.textureFor(game.coverUrl)) {
        SDL_RenderCopy(frame.renderer, texture, nullptr, &cover);
    } else if (frame.state.covers.failed(game.coverUrl)) {
        drawCoverPlaceholder(frame.renderer, cover, "No cover");
    } else {
        drawCoverPlaceholder(frame.renderer, cover, "Loading cover...");
        frame.state.covers.request(game.coverUrl, game.title, frame.config);
    }
    const SDL_Rect outline{cover.x - 2, cover.y - 2, cover.w + 4, cover.h + 4};
    SDL_SetRenderDrawColor(frame.renderer, 255, 255, 255, 255);
    SDL_RenderDrawRect(frame.renderer, &outline);
}

} // namespace

void drawDetailView(const FrameContext& frame, ViewChrome& chrome) {
    SDL_Renderer* renderer = frame.renderer;
    chrome.header = "DETAIL";
    chrome.controls = frame.config.saveSync ? "A=queue+open X=sync save B=back Y=queue Plus=exit"
                                            : "A=queue+open B=back Y=queue Plus=exit";
    if (frame.snap.romsVisible.empty()) {
        drawText(renderer, 80, 120, "No ROM selected.", kWhite);
        return;
    }

    const Game& game = frame.snap.romsVisible[0];
    chrome.header = "DETAIL [" + fitText(game.title, 760) + "]";

    const SDL_Rect cover{70, 110, 240, 240};
    drawCover(frame, game, cover);

    const SDL_Rect info{330, 110, 880, 240};
    fillRect(renderer, info, SDL_Color{32, 64, 130, 220});
    drawText(renderer, cover.x + 12, cover.y + cover.h + 16,
             fitText(game.title, kScreenWidth - cover.x - 12 - kTextMargin * 2), kWhite);

    const int textX = info.x + 16;
    constexpr int kLineHeight = 40;
    int y = info.y + 16;
    // "Label=value", with the value cut to what is left of the panel's width.
    auto field = [&](const std::string& label, const std::string& value) {
        drawText(renderer, textX, y, label + fitText(value, info.w - 32 - textWidth(label)), kWhite);
        y += kLineHeight;
    };
    field("Platform=", game.platformSlug.empty() ? game.platformId : game.platformSlug);
    field("Size=", humanSize(game.sizeBytes));
    field("ID=", game.id);
    field("FsName=", game.fsName);
    drawText(renderer, textX, y, "Queue size=" + std::to_string(frame.snap.queueCount), kWhite);
}

} // namespace romm::ui
