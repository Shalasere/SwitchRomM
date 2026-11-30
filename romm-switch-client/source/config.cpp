#include "romm/config.hpp"
#include "romm/paths.hpp"
#include "romm/logger.hpp"
#include "romm/json.hpp"
#include <initializer_list>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <cctype>
#include <sstream>

namespace romm {

// Timeouts must be at least 1 s: 0 would disable curl's stall detection, so a dead
// connection could hang a download (and app exit) indefinitely.
static bool setHttpTimeoutSeconds(long secs, Config& cfg) {
    if (secs < 1 || secs > 3600) {
        return false;
    }
    cfg.httpTimeoutSeconds = static_cast<int>(secs);
    return true;
}

namespace {
void setConfigError(std::string& outError, ErrorInfo* outInfo, const std::string& detail, ErrorCode code,
                    const char* userMessage) {
    outError = detail;
    if (!outInfo) {
        return;
    }
    outInfo->category = ErrorCategory::Config;
    outInfo->code = code;
    outInfo->httpStatus = 0;
    outInfo->retryable = false;
    outInfo->userMessage = userMessage;
    outInfo->detail = detail;
}
} // namespace

static std::string toLower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

static bool hasSupportedHttpScheme(const std::string& url) {
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

static void trim(std::string& s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) {
        i++;
    }
    s = s.substr(i);
}

// Strip trailing inline comments for dotenv-style parsing.
// Rules (pragmatic):
// - Full-line comments are handled elsewhere (# or ; after trimming).
// - For unquoted values: treat " #..." or " ;..." (comment delimiter preceded by whitespace) as a comment.
//   This preserves values like "abc#123" (no whitespace).
// - For quoted values: capture the quoted string and ignore any trailing " #..." / " ;...".
static void stripInlineComment(std::string& val) {
    trim(val);
    if (val.empty()) {
        return;
    }

    if (val.front() == '"') {
        // Parse a simple quoted value with basic backslash escaping.
        std::string out;
        out.reserve(val.size());
        bool escaped = false;
        size_t i = 1;
        for (; i < val.size(); ++i) {
            char c = val[i];
            if (escaped) {
                out.push_back(c);
                escaped = false;
                continue;
            }
            if (c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"') {
                // End quote.
                ++i;
                break;
            }
            out.push_back(c);
        }
        val = out;
        (void)i;
        return;
    }

    // Unquoted: strip a comment marker if preceded by whitespace.
    for (size_t i = 0; i < val.size(); ++i) {
        char c = val[i];
        if ((c == '#' || c == ';') && i > 0 && std::isspace(static_cast<unsigned char>(val[i - 1]))) {
            size_t cut = i;
            while (cut > 0 && std::isspace(static_cast<unsigned char>(val[cut - 1]))) {
                cut--;
            }
            val = val.substr(0, cut);
            trim(val);
            return;
        }
    }
}

static bool parseEnvStream(std::istream& in, Config& outCfg) {
    std::string line;
    while (std::getline(in, line)) {
        trim(line);
        if (line.empty()) {
            continue;
        }

        // Allow common "export KEY=VALUE" style lines.
        if (line.rfind("export ", 0) == 0) {
            line = line.substr(7);
            trim(line);
            if (line.empty()) {
                continue;
            }
        }

        if (line[0] == '#' || line[0] == ';') {
            continue;
        }
        auto pos = line.find('=');
        if (pos == std::string::npos) {
            continue;
        }
        std::string key = toLower(line.substr(0, pos));
        std::string val = line.substr(pos + 1);
        trim(key);
        trim(val);
        stripInlineComment(val);
        if (key == "server_url") {
            outCfg.serverUrl = val;
        } else if (key == "api_token") {
            outCfg.apiToken = val;
        } else if (key == "username") {
            outCfg.username = val;
        } else if (key == "password") {
            outCfg.password = val;
        } else if (key == "platform") {
            outCfg.platform = val;
        } else if (key == "download_dir") {
            outCfg.downloadDir = val;
        } else if (key == "http_timeout_seconds") {
            char* end = nullptr;
            errno = 0;
            long secs = std::strtol(val.c_str(), &end, 10);
            if (errno != 0 || end == val.c_str() || *end != '\0' || !setHttpTimeoutSeconds(secs, outCfg)) {
                logLine("Ignoring invalid HTTP_TIMEOUT_SECONDS (expected 1-3600): " + val);
            }
        } else if (key == "fat32_safe") {
            std::string v = toLower(val);
            outCfg.fat32Safe = (v == "1" || v == "true" || v == "yes");
        } else if (key == "log_level") {
            outCfg.logLevel = toLower(val);
        } else if (key == "speed_test_url") {
            outCfg.speedTestUrl = val;
        } else if (key == "platform_prefs_mode") {
            outCfg.platformPrefsMode = val;
        } else if (key == "platform_prefs_sd") {
            outCfg.platformPrefsPathSd = val;
        } else if (key == "platform_prefs_romfs") {
            outCfg.platformPrefsPathRomfs = val;
        }
    }
    return true;
}

static bool parseEnv(const std::string& path, Config& outCfg) {
    std::ifstream f(path);
    if (!f) {
        return false;
    }
    return parseEnvStream(f, outCfg);
}

constexpr int kConfigSchemaLegacy = 0;
constexpr int kConfigSchemaCurrent = 1;

// Older key names a schema 0 file may use for each current key, tried in this order.
struct LegacyKeys {
    const char* key;
    std::initializer_list<const char*> aliases;
};

const LegacyKeys kLegacyKeys[] = {
    {"server_url", {"SERVER_URL", "serverUrl"}},
    {"api_token", {"API_TOKEN", "apiToken"}},
    {"username", {"USERNAME"}},
    {"password", {"PASSWORD"}},
    {"platform", {"PLATFORM", "platform_id"}},
    {"download_dir", {"DOWNLOAD_DIR", "downloadDir", "download_path"}},
    {"http_timeout_seconds", {"HTTP_TIMEOUT_SECONDS", "httpTimeoutSeconds", "timeout_seconds"}},
    {"fat32_safe", {"FAT32_SAFE", "fat32Safe", "fat32_split"}},
    {"log_level", {"LOG_LEVEL", "logLevel"}},
    {"speed_test_url", {"SPEED_TEST_URL", "speedTestUrl"}},
    {"platform_prefs_mode", {"PLATFORM_PREFS_MODE", "platformPrefsMode"}},
    {"platform_prefs_sd", {"PLATFORM_PREFS_SD", "platformPrefsSd"}},
    {"platform_prefs_romfs", {"PLATFORM_PREFS_ROMFS", "platformPrefsRomfs"}},
};

// `key` from the config object. A schema 0 file may name it the old way instead.
static json::Value configValue(json::Value obj, const char* key, int fileSchema) {
    json::Value value = obj[key];
    if (value || fileSchema != kConfigSchemaLegacy) {
        return value;
    }
    for (const auto& entry : kLegacyKeys) {
        if (std::string(entry.key) != key) {
            continue;
        }
        for (const char* alias : entry.aliases) {
            if (json::Value old = obj[alias]) {
                return old;
            }
        }
    }
    return value;
}

static bool readSchemaVersion(json::Value obj, int& outVersion, std::string& outError) {
    outVersion = kConfigSchemaLegacy; // missing schema_version implies legacy schema.
    const json::Value version = obj["schema_version"];
    if (!version) {
        return true;
    }
    if (!version.isNumber()) {
        outError = "Invalid config JSON: schema_version must be a number.";
        return false;
    }
    const int64_t n = version.integer().value_or(0);
    if (n < 0) {
        outError = "Invalid config JSON: schema_version must be non-negative.";
        return false;
    }
    if (n > kConfigSchemaCurrent) {
        outError = "Unsupported config schema_version " + std::to_string(n) + "; max supported is " +
                   std::to_string(kConfigSchemaCurrent) + ".";
        return false;
    }
    outVersion = static_cast<int>(n);
    return true;
}

static bool parseJsonObject(json::Value obj, Config& outCfg, std::string& outError) {
    int fileSchema = kConfigSchemaLegacy;
    if (!readSchemaVersion(obj, fileSchema, outError)) {
        return false;
    }
    // Schema 0 differs only in key names, which configValue accepts.
    outCfg.schemaVersion = kConfigSchemaCurrent;

    auto getStr = [&](const char* key, std::string& out) {
        if (auto value = configValue(obj, key, fileSchema).string()) {
            out = *value;
        }
    };
    getStr("server_url", outCfg.serverUrl);
    getStr("api_token", outCfg.apiToken);
    getStr("username", outCfg.username);
    getStr("password", outCfg.password);
    getStr("platform", outCfg.platform);
    getStr("download_dir", outCfg.downloadDir);
    if (auto timeout = configValue(obj, "http_timeout_seconds", fileSchema).integer()) {
        if (!setHttpTimeoutSeconds(static_cast<long>(*timeout), outCfg)) {
            logLine("Ignoring invalid http_timeout_seconds (expected 1-3600)");
        }
    }
    if (auto fat32 = configValue(obj, "fat32_safe", fileSchema).boolean()) {
        outCfg.fat32Safe = *fat32;
    }
    {
        std::string lvl;
        getStr("log_level", lvl);
        if (!lvl.empty()) {
            outCfg.logLevel = toLower(lvl);
        }
    }
    getStr("speed_test_url", outCfg.speedTestUrl);
    getStr("platform_prefs_mode", outCfg.platformPrefsMode);
    getStr("platform_prefs_sd", outCfg.platformPrefsPathSd);
    getStr("platform_prefs_romfs", outCfg.platformPrefsPathRomfs);
    return true;
}

static bool parseJson(const std::string& path, Config& outCfg, std::string& outError) {
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file) {
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    json::Document doc;
    if (!doc.parse(content) || !doc.root().isObject()) {
        outError = "Invalid config JSON.";
        return true; // file found but bad
    }
    if (!parseJsonObject(doc.root(), outCfg, outError)) {
        return true; // file found but invalid/incompatible
    }
    return true;
}

bool loadConfig(Config& outCfg, std::string& outError, ErrorInfo* outInfo, const std::string& envPath,
                const std::string& jsonPath) {
    if (outInfo) {
        *outInfo = ErrorInfo{};
    }
    outError.clear();

    bool envTried = parseEnv(envPath, outCfg);
    bool jsonTried = parseJson(jsonPath, outCfg, outError);

    if (!envTried && !jsonTried) {
        setConfigError(outError, outInfo, "Missing config: place .env at " + envPath, ErrorCode::ConfigMissing,
                       "Configuration file is missing.");
        return false;
    }

    if (outCfg.serverUrl.empty() || outCfg.downloadDir.empty()) {
        if (outError.empty()) {
            setConfigError(outError, outInfo, "Config missing server_url or download_dir.",
                           ErrorCode::MissingRequiredField, "Required config field is missing.");
        } else if (outInfo) {
            *outInfo = classifyError(outError, ErrorCategory::Config);
        }
        return false;
    }

    if (!hasSupportedHttpScheme(outCfg.serverUrl)) {
        setConfigError(outError, outInfo, "server_url must start with http:// or https://.",
                       ErrorCode::ConfigUnsupported, "Server URL must use http or https.");
        return false;
    }

    outError.clear();
    return true;
}

} // namespace romm
