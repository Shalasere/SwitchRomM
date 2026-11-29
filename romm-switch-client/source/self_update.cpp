#include "romm/self_update.hpp"

#include "romm/update.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace romm {

static void trimAsciiWhitespace(std::string& s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
        i++;
    }
    if (i) {
        s.erase(0, i);
    }
}

std::string canonicalSelfNroPath(const std::string& argv0, const std::string& fallback) {
    if (argv0.find("sdmc:/switch/") == 0 && argv0.find(".nro") != std::string::npos) {
        return argv0;
    }
    return fallback;
}

bool readTextFileTrim(const std::string& path, std::string& out) {
    out.clear();
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    char buf[4096];
    size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    buf[n] = 0;
    out = buf;
    trimAsciiWhitespace(out);
    return true;
}

bool writeTextFileEnsureParent(const std::string& path, const std::string& text) {
    auto openFile = [&]() -> std::FILE* {
        return std::fopen(path.c_str(), "wb");
    };
    std::FILE* f = openFile();
    if (!f) {
        std::error_code ec;
        std::filesystem::path pp(path);
        std::filesystem::create_directories(pp.parent_path(), ec);
        f = openFile();
    }
    if (!f) {
        return false;
    }
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = std::fwrite("\n", 1, 1, f) == 1 && ok;
    ok = std::fclose(f) == 0 && ok;
    return ok;
}

void removeFileBestEffort(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

bool fileLooksLikeNro(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    // NRO files have the "NRO0" magic at offset 0x10 (preceded by a small startup header).
    // Some tools may produce files with "NRO0" at offset 0; accept both.
    unsigned char hdr[0x14]{};
    size_t n = std::fread(hdr, 1, sizeof(hdr), f);
    std::fclose(f);
    if (n < 4) {
        return false;
    }
    auto isMagicAt = [&](size_t off) -> bool {
        if (n < off + 4) {
            return false;
        }
        return hdr[off + 0] == 'N' && hdr[off + 1] == 'R' && hdr[off + 2] == 'O' && hdr[off + 3] == '0';
    };
    return isMagicAt(0) || isMagicAt(0x10);
}

std::string computeUpdateDirFromDownloadDir(const std::string& downloadDir) {
    if (downloadDir.empty()) {
        return "sdmc:/switch/romm_switch_client/app_update";
    }
    // Keep behavior simple and predictable, even for "sdmc:/..." scheme paths.
    if (!downloadDir.empty() && (downloadDir.back() == '/' || downloadDir.back() == '\\')) {
        return downloadDir.substr(0, downloadDir.size() - 1) + "/app_update";
    }
    return downloadDir + "/app_update";
}

std::string defaultStagedUpdatePath(const std::string& updateDir) {
    return (std::filesystem::path(updateDir) / "romm-switch-client.nro.new").string();
}

std::string defaultBackupPath(const std::string& updateDir) {
    return (std::filesystem::path(updateDir) / "romm-switch-client.nro.bak").string();
}

std::string pendingUpdateText(const PendingUpdate& p) {
    return "path=" + p.path + "\nsha256=" + p.sha256 + "\nsize=" + std::to_string(p.size) + "\nversion=" + p.version +
           "\n";
}

bool parsePendingUpdate(const std::string& text, PendingUpdate& out) {
    out = PendingUpdate{};
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(start, end - start);
        start = end + 1;
        trimAsciiWhitespace(line);
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "path") {
            out.path = value;
        } else if (key == "sha256") {
            out.sha256 = value;
        } else if (key == "version") {
            out.version = value;
        } else if (key == "size" && !value.empty() &&
                   std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isdigit(c); }) &&
                   value.size() < 20) {
            out.size = std::strtoull(value.c_str(), nullptr, 10);
        }
    }
    return !out.path.empty() && out.sha256.size() == 64 && out.size > 0 && !out.version.empty();
}

ApplySelfUpdateResult applyPendingSelfUpdate(const std::string& selfNroPath, const std::string& pendingPath,
                                             const std::string& currentVersion, const FileHasher& hashFile,
                                             const std::function<void(const std::string&)>& logFn) {
    ApplySelfUpdateResult out;
    std::string text;
    if (!readTextFileTrim(pendingPath, text) || text.empty()) {
        return out;
    }
    out.hadPending = true;
    PendingUpdate pending;
    const bool recordOk = parsePendingUpdate(text, pending);
    out.stagedPath = pending.path;

    // Delete any leftover partial next to the staged file.
    if (!pending.path.empty()) {
        removeFileBestEffort(pending.path + ".part");
    }

    // Anything that does not match what was verified at download time is discarded, not installed.
    auto discard = [&](const std::string& why) {
        if (logFn) {
            logFn("Self-update not applied: " + why);
        }
        // The staged file itself is left alone: the record names it, and a damaged record must not
        // be able to delete an arbitrary file. The next download overwrites it.
        removeFileBestEffort(pendingPath);
        out.pendingCleared = true;
        out.error = "Pending update discarded: " + why;
        return out;
    };
    if (!recordOk) {
        return discard("the pending record is incomplete");
    }
    if (compareVersions(pending.version, currentVersion) <= 0) {
        return discard(pending.version + " is not newer than the running " + currentVersion);
    }
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(pending.path, ec);
    if (ec || size != pending.size || !fileLooksLikeNro(pending.path)) {
        return discard("the staged file is missing or has the wrong size");
    }
    if (!hashFile || hashFile(pending.path) != pending.sha256) {
        return discard("the staged file no longer matches its SHA-256");
    }
    const std::string staged = pending.path;

    std::filesystem::path sp(staged);
    std::string updateDir = sp.parent_path().string();
    std::string bak = defaultBackupPath(updateDir);

    // Keep only last backup.
    removeFileBestEffort(bak);

    ec.clear();
    std::filesystem::rename(selfNroPath, bak, ec);
    if (ec) {
        if (logFn) {
            logFn("Self-update apply: could not move current NRO to backup: " + ec.message());
        }
    }

    ec.clear();
    std::filesystem::rename(staged, selfNroPath, ec);
    if (ec) {
        if (logFn) {
            logFn("Self-update apply failed: " + ec.message());
        }
        // Best-effort restore backup if we created one.
        std::error_code ec2;
        if (std::filesystem::exists(bak, ec2) && !ec2) {
            std::filesystem::rename(bak, selfNroPath, ec2);
        }
        out.error = "Apply failed.";
        return out;
    }

    if (logFn) {
        logFn("Self-update applied successfully.");
    }
    removeFileBestEffort(pendingPath);
    out.pendingCleared = true;
    out.applied = true;
    return out;
}

} // namespace romm
