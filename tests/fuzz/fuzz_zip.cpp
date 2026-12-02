// Fuzz target: .iwd (ZIP) reading (docs/spec/filesystem.md): the central directory, local headers, stored and deflated
// entries with their CRC, and the VFS over a folder holding the pack.
#include "fs/vfs.h"
#include "fs/zip_archive.h"
#include "fuzz.h"
#include "tempdir.h"

#include <map>
#include <stdexcept>
#include <zlib.h>

using namespace iw2;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x100000) return 0;
    fuzz::writeTree(std::map<std::string, std::string>{{"iw_fuzz.iwd", std::string(reinterpret_cast<const char*>(data), size)}});
    try {
        const fs::ZipArchive zip(fuzz::tempDir() / "iw_fuzz.iwd");
        for (const auto& e : zip.entries()) {
            try {
                zip.read(e);
            } catch (const std::exception&) {
            }
        }
    } catch (const std::exception&) {
    }
    try {
        fs::Vfs vfs;
        vfs.mountDirectory(fuzz::tempDir());
        for (const std::string& p : vfs.list()) {
            vfs.sourceOf(p);
            vfs.read(p);
        }
    } catch (const std::exception&) {
    }
    return 0;
}

namespace {
// A ZIP with the given entries, stored (method 0) or deflated (method 8).
std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files, bool useDeflate) {
    using namespace iw2::fuzz;
    std::string out, central;
    for (const auto& [name, text] : files) {
        std::string payload = text;
        if (useDeflate) {
            uLongf n = compressBound(static_cast<uLong>(text.size()));
            std::string z(n, '\0');
            z_stream s{};
            deflateInit2(&s, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
            s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
            s.avail_in = static_cast<uInt>(text.size());
            s.next_out = reinterpret_cast<Bytef*>(z.data());
            s.avail_out = static_cast<uInt>(z.size());
            deflate(&s, Z_FINISH);
            z.resize(s.total_out);
            deflateEnd(&s);
            payload = z;
        }
        const uint32_t crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(text.data()), static_cast<uInt>(text.size())));
        const uint32_t offset = static_cast<uint32_t>(out.size());
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0); put16(out, useDeflate ? 8 : 0); put32(out, 0);
        put32(out, crc); put32(out, static_cast<uint32_t>(payload.size())); put32(out, static_cast<uint32_t>(text.size()));
        put16(out, static_cast<int>(name.size())); put16(out, 0);
        out += name + payload;
        put32(central, 0x02014b50); put16(central, 20); put16(central, 20); put16(central, 0); put16(central, useDeflate ? 8 : 0);
        put32(central, 0); put32(central, crc); put32(central, static_cast<uint32_t>(payload.size()));
        put32(central, static_cast<uint32_t>(text.size())); put16(central, static_cast<int>(name.size()));
        put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0); put32(central, 0); put32(central, offset);
        central += name;
    }
    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    out += central;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0);
    put16(out, static_cast<int>(files.size())); put16(out, static_cast<int>(files.size()));
    put32(out, static_cast<uint32_t>(central.size())); put32(out, cdOffset); put16(out, 0);
    return out;
}
} // namespace

std::vector<std::string> iw2FuzzSeeds() {
    const std::vector<std::pair<std::string, std::string>> files = {
        {"maps/mp/fuzz.gsc", "main()\n{\n}\n"}, {"ui/fuzz.menu", std::string(300, 'm')}, {"dir/", ""}};
    return {makeZip(files, false), makeZip(files, true), makeZip({}, false)};
}
