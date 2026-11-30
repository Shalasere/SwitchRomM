#include "romm/ui/cover_cache.hpp"

#include "romm/api.hpp"
#include "romm/logger.hpp"

#include <vector>

namespace romm::ui {

namespace {

constexpr int kBytesPerPixel = 4; // CoverLoader decodes to RGBA

bool fetchCoverData(const std::string& url, const Config& cfg, std::vector<unsigned char>& outData, std::string& err) {
    std::string body;
    if (!fetchBinary(cfg, url, body, err)) {
        return false;
    }
    outData.assign(body.begin(), body.end());
    return true;
}

} // namespace

void CoverCache::start() {
    loader_.start(fetchCoverData);
}

void CoverCache::stop() {
    loader_.stop();
}

void CoverCache::uploadFinishedCover(SDL_Renderer* renderer) {
    auto result = loader_.poll();
    if (!result || !renderer) {
        return;
    }
    if (!result->ok || result->pixels.empty()) {
        logWarn("Cover fetch failed for " + result->title + ": " + result->error);
        failedUrl_ = result->url; // not retried until another cover has been shown
        return;
    }
    SDL_Texture* texture =
        SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, result->w, result->h);
    if (texture && SDL_UpdateTexture(texture, nullptr, result->pixels.data(), result->w * kBytesPerPixel) == 0) {
        SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
        releaseTexture();
        texture_ = texture;
        textureUrl_ = result->url;
        logLine("Loaded cover for " + result->title + " (" + std::to_string(result->w) + "x" +
                std::to_string(result->h) + ")");
        return;
    }
    if (texture) {
        SDL_DestroyTexture(texture);
    }
    logWarn("Cover texture upload failed for " + result->title);
}

SDL_Texture* CoverCache::textureFor(const std::string& url) const {
    return (texture_ && url == textureUrl_) ? texture_ : nullptr;
}

bool CoverCache::failed(const std::string& url) const {
    return !url.empty() && url == failedUrl_;
}

void CoverCache::request(const std::string& url, const std::string& title, const Config& config) {
    if (failed(url)) {
        return;
    }
    if (url != lastRequestedUrl_) {
        logLine("Requesting cover: " + url);
        lastRequestedUrl_ = url;
        failedUrl_.clear(); // a different cover: allow one more try at the failed one later
    } else {
        logDebug("Cover already requested: " + url, "COVER");
    }
    loader_.request(CoverJob{url, title, config}, textureUrl_);
}

void CoverCache::releaseTexture() {
    if (texture_) {
        SDL_DestroyTexture(texture_);
        texture_ = nullptr;
    }
}

} // namespace romm::ui
