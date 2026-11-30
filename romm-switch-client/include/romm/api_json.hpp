#pragma once

// Turning RomM's JSON responses into models. Used by api.cpp; the host tests reach these through
// the *Test hooks in tests/include/api_test_hooks.hpp.

#include "romm/config.hpp"
#include "romm/errors.hpp"
#include "romm/json.hpp"
#include "romm/models.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace romm {

// Store `detail` as the error message and, if asked, a classified ErrorInfo for it.
void setApiError(std::string& outError, ErrorInfo* outInfo, const std::string& detail, ErrorCategory hint);

// /api/platforms: a bare array or {"items": [...]}. Platforms without an id are skipped.
bool parsePlatforms(const std::string& body, std::vector<Platform>& platforms, std::string& err);

struct ParsedGamesPayload {
    std::vector<Game> games;
    size_t total{0};
    bool totalKnown{false}; // the server reported a total, so paging can stop exactly
};

// A page of ROMs from /api/roms or /api/search/roms. ROMs without platform info get
// `platformId`; relative cover URLs are made absolute against `serverUrl`.
bool parseGamesPayload(const std::string& body, const std::string& platformId, const std::string& serverUrl,
                       ParsedGamesPayload& out, std::string& err);

// The ROM's cover: the small cover, else cover_url, else assets.cover, made absolute. Leaves
// `coverUrl` alone when there is none.
void readCoverUrl(json::Value rom, const std::string& serverUrl, std::string& coverUrl);

// /api/roms/{id} (source/rom_detail_json.cpp): fill in the ROM's files, cover and primary file. Fails if a game file is
// flagged missing on the server or no usable file remains.
bool parseDetailedRom(const Config& cfg, const std::string& body, Game& g, std::string& outError, ErrorInfo* outInfo);

// A short, order-independent fingerprint of an identifiers response, used to tell whether a
// platform's ROM list changed without downloading it again.
bool parseIdentifiersDigestBody(const std::string& body, std::string& outDigest, std::string& err);

} // namespace romm
