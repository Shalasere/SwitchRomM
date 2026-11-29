#pragma once

#include <functional>
#include <string>
#include <vector>
#include "romm/models.hpp"

namespace romm {
struct Config;
bool parseDetailedRomTest(const Config& cfg, const std::string& body, Game& g, std::string& err);

struct HttpResponse;
bool httpRequestStreamMock(const std::string& rawResponse, HttpResponse& resp,
                           const std::function<bool(const char*, size_t)>& onData, std::string& err);

bool parseGamesTest(const std::string& body, const std::string& platformId, const std::string& serverUrl,
                    std::vector<Game>& outGames, std::string& err);

bool parsePlatformsTest(const std::string& body, std::vector<Platform>& outPlatforms, std::string& err);

bool parseIdentifiersDigestTest(const std::string& body, std::string& outDigest, std::string& err);
} // namespace romm
