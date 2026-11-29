#pragma once

// Run the real loadConfig on config text written to a temporary file. Like a fresh install, the
// config starts without a download directory, so tests must supply every required field.

#include "romm/config.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace testcfg {

inline bool loadFromText(const std::string& contents, const char* fileName, romm::Config& cfg, std::string& err,
                         romm::ErrorInfo* info) {
    namespace fs = std::filesystem;
    std::random_device rd;
    const fs::path dir = fs::temp_directory_path() / ("romm_cfg_" + std::to_string(rd()));
    fs::create_directories(dir);
    std::ofstream(dir / fileName, std::ios::binary) << contents;
    cfg = romm::Config{};
    cfg.downloadDir.clear();
    const fs::path env = dir / ".env";
    const fs::path json = dir / "config.json";
    const bool ok = romm::loadConfig(cfg, err, info, env.string(), json.string());
    std::error_code ec;
    fs::remove_all(dir, ec);
    return ok;
}

inline bool fromEnv(const std::string& contents, romm::Config& cfg, std::string& err, romm::ErrorInfo* info = nullptr) {
    return loadFromText(contents, ".env", cfg, err, info);
}

inline bool fromJson(const std::string& contents, romm::Config& cfg, std::string& err,
                     romm::ErrorInfo* info = nullptr) {
    return loadFromText(contents, "config.json", cfg, err, info);
}

} // namespace testcfg
