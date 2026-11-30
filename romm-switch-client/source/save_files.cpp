#include "romm/save_files.hpp"

extern "C" {
#include "md5.h" // vendored C, without C++ guards
}
#include "romm/util.hpp"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sys/stat.h>

namespace romm {

namespace fs = std::filesystem;

namespace {

std::string readWholeFile(const std::string& path, bool& ok) {
    std::ifstream in(path, std::ios::binary);
    ok = static_cast<bool>(in);
    return ok ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string();
}

bool writeWholeFile(const std::string& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    return out.good();
}

std::string utcStamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&now, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tm);
    return buf;
}

} // namespace

std::string md5Hex(const std::string& bytes) {
    MD5_CTX ctx;
    MD5_Init(&ctx);
    MD5_Update(&ctx, bytes.data(), static_cast<unsigned long>(bytes.size()));
    unsigned char digest[16];
    MD5_Final(digest, &ctx);
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (unsigned char c : digest) {
        out.push_back(hex[c >> 4]);
        out.push_back(hex[c & 15]);
    }
    return out;
}

std::vector<std::pair<std::string, uint64_t>> romFilesIn(const std::string& romFolder) {
    std::vector<std::pair<std::string, uint64_t>> files;
    std::error_code ec;
    fs::recursive_directory_iterator it(romFolder, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc)) {
            continue;
        }
        const uint64_t size = it->file_size(entryEc);
        // Lexical: fs::relative resolves real paths, which fails on the Switch's "sdmc:" paths.
        std::string rel = it->path().lexically_relative(romFolder).generic_string();
        if (rel.empty() || rel.rfind("..", 0) == 0) {
            rel = it->path().filename().string();
        }
        files.emplace_back(rel, entryEc ? 0 : size);
    }
    return files;
}

namespace {

// Files in the save folder and one folder below it whose lower-cased name `matches` accepts.
template <typename Match>
std::vector<std::string> scanSaveFolders(const std::string& saveDir, Match matches) {
    std::vector<std::string> found;
    auto scan = [&](const fs::path& dir) {
        std::error_code ec;
        for (fs::directory_iterator it(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code entryEc;
            if (it->is_regular_file(entryEc) && matches(util::toLowerAscii(it->path().filename().string()))) {
                found.push_back(it->path().string());
            }
        }
    };
    scan(saveDir);
    std::error_code ec;
    for (fs::directory_iterator it(saveDir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code entryEc;
        if (it->is_directory(entryEc)) {
            scan(it->path());
        }
    }
    return found;
}

} // namespace

std::vector<std::string> findInterruptedSaves(const std::string& saveDir, const std::string& stem) {
    const std::string base = util::toLowerAscii(stem);
    const std::string suffix = kSetAsideSuffix;
    return scanSaveFolders(saveDir, [&](const std::string& name) {
        return name == base + ".srm" + suffix || name == base + ".sav" + suffix;
    });
}

std::vector<std::string> findSaveFiles(const std::string& saveDir, const std::string& stem) {
    if (stem.empty()) {
        return {};
    }
    const std::string base = util::toLowerAscii(stem);
    return scanSaveFolders(saveDir,
                           [&](const std::string& name) { return name == base + ".srm" || name == base + ".sav"; });
}

std::optional<LocalSave> readLocalSave(const std::string& path) {
    bool ok = false;
    const std::string bytes = readWholeFile(path, ok);
    if (!ok) {
        return std::nullopt;
    }
    LocalSave save;
    save.path = path;
    save.sizeBytes = bytes.size();
    save.md5 = md5Hex(bytes);
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0) {
        save.modifiedAt = static_cast<int64_t>(st.st_mtime);
    }
    return save;
}

bool writeSaveSafely(const std::string& path, const std::string& bytes, const std::string& backupDir,
                     std::string& err) {
    std::error_code ec;
    const fs::path target(path);
    const bool existed = fs::exists(target, ec);
    if (ec) {
        err = "Could not check the console's save: " + ec.message();
        return false;
    }
    const std::string aside = path + kSetAsideSuffix;
    if (fs::exists(aside, ec)) {
        err = "A save from an interrupted sync is still at " + aside + "; check it, then delete it";
        return false;
    }
    if (existed) {
        fs::create_directories(backupDir, ec);
        const fs::path backup =
            fs::path(backupDir) / (target.stem().string() + " " + utcStamp() + target.extension().string());
        bool ok = false;
        const std::string old = readWholeFile(path, ok);
        if (!ok || !writeWholeFile(backup.string(), old)) {
            err = "Could not back up the console's save to " + backup.string() + "; nothing was changed";
            return false;
        }
    } else {
        fs::create_directories(target.parent_path(), ec);
    }
    const std::string tmp = path + ".romm-tmp";
    if (!writeWholeFile(tmp, bytes)) {
        fs::remove(tmp, ec);
        err = "Could not write the new save";
        return false;
    }
    // Horizon's rename does not replace a file: move the old one aside, then the new one in.
    if (existed) {
        fs::rename(target, aside, ec);
        if (ec) {
            fs::remove(tmp, ec);
            err = "Could not replace the save: " + ec.message();
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        std::error_code restore;
        if (existed) {
            fs::rename(aside, target, restore); // put the old save back
        }
        err = "Could not replace the save: " + ec.message();
        return false;
    }
    if (existed) {
        fs::remove(aside, ec);
    }
    return true;
}

} // namespace romm
