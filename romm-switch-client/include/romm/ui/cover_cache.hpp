#pragma once

#include "romm/config.hpp"
#include "romm/cover_loader.hpp"

#include <SDL2/SDL.h>
#include <string>

namespace romm::ui {

// Holds the box art texture for the DETAIL view. Covers are fetched and decoded off the UI thread
// by CoverLoader; only the most recent one is kept, since the view shows a single ROM at a time.
class CoverCache {
public:
    CoverCache() = default;
    CoverCache(const CoverCache&) = delete;
    CoverCache& operator=(const CoverCache&) = delete;

    void start();
    void stop();

    // Turn a finished download into a texture. Call once per frame on the render thread.
    void uploadFinishedCover(SDL_Renderer* renderer);

    // The texture for `url`, or nullptr while it is not loaded yet.
    SDL_Texture* textureFor(const std::string& url) const;

    // The last fetch of `url` failed (missing, too large or undecodable).
    bool failed(const std::string& url) const;

    // Ask for `url` to be fetched; repeated requests for the same cover, or for one that just
    // failed, are ignored.
    void request(const std::string& url, const std::string& title, const Config& config);

    // Free the texture. Must run before the SDL renderer is destroyed.
    void releaseTexture();

private:
    CoverLoader loader_;
    SDL_Texture* texture_{nullptr};
    std::string textureUrl_;
    std::string lastRequestedUrl_;
    std::string failedUrl_;
};

} // namespace romm::ui
