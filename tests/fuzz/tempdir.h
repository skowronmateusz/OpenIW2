// A private temporary folder per fuzzing process, for loaders that read through the VFS (loose files, .iwd packs).
#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace iw2::fuzz {

inline const std::filesystem::path& tempDir() {
    static const std::filesystem::path dir = [] {
        const char* t = std::getenv("TMPDIR");
        auto d = std::filesystem::path(t && *t ? t : "/tmp") / ("iw2fuzz-" + std::to_string(getpid()));
        std::filesystem::remove_all(d);
        std::filesystem::create_directories(d);
        std::atexit([] { std::error_code ec; std::filesystem::remove_all(tempDir(), ec); });
        return d;
    }();
    return dir;
}

// Empties the folder and writes `files` (relative path -> contents).
template <class Files>
void writeTree(const Files& files) {
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(tempDir(), ec)) std::filesystem::remove_all(e.path(), ec);
    for (const auto& [rel, text] : files) {
        const auto p = tempDir() / rel;
        std::filesystem::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary).write(text.data(), static_cast<std::streamsize>(text.size()));
    }
}

} // namespace iw2::fuzz
