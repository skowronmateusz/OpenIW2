// Read-only ZIP archive reader used for .iwd asset packs.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace iw2::fs {

struct ZipEntry {
    std::string name;            // path as stored in the archive, '/' separated
    uint16_t method = 0;         // 0 = stored, 8 = deflate
    uint32_t crc32 = 0;
    uint32_t compressedSize = 0;
    uint32_t uncompressedSize = 0;
    uint32_t localHeaderOffset = 0;
};

class ZipArchive {
public:
    // Opens the archive and reads its central directory. Throws std::runtime_error on failure.
    explicit ZipArchive(std::filesystem::path path);
    ~ZipArchive();
    ZipArchive(const ZipArchive&) = delete;
    ZipArchive& operator=(const ZipArchive&) = delete;

    const std::filesystem::path& path() const { return path_; }
    const std::vector<ZipEntry>& entries() const { return entries_; }

    // Reads and decompresses one entry, verifying its CRC-32. Throws on failure. Safe to call from several threads at
    // once: the file is read with positional reads, so no seek position or stream state is shared between callers.
    std::vector<uint8_t> read(const ZipEntry& entry) const;

private:
    void parseCentralDirectory();

    std::filesystem::path path_;
    std::vector<ZipEntry> entries_;
    uint64_t size_ = 0;  // file size
    int fd_ = -1;        // read-only descriptor, only used with pread()
};

} // namespace iw2::fs
