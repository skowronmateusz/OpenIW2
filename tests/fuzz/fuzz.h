// Shared pieces of the fuzz targets (tests/fuzz/README.md). Every target defines LLVMFuzzerTestOneInput and iw2FuzzSeeds:
// small inputs made by the target itself (never game files), written to the seed corpus before a fuzzing run and replayed
// by the regression tests of the normal build.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

std::vector<std::string> iw2FuzzSeeds();

namespace iw2::fuzz {

// Consumes a fuzz input front to back; past the end every read yields zeros / empty.
class Input {
public:
    Input(const uint8_t* data, size_t size) : p_(data), end_(data + size) {}
    bool empty() const { return p_ >= end_; }
    size_t left() const { return static_cast<size_t>(end_ - p_); }
    uint8_t u8() { return p_ < end_ ? *p_++ : 0; }
    uint16_t u16() { const uint16_t lo = u8(); return static_cast<uint16_t>(lo | (u8() << 8)); }
    uint32_t u32() { const uint32_t lo = u16(); return lo | (static_cast<uint32_t>(u16()) << 16); }
    std::string bytes(size_t n) {
        n = std::min(n, left());
        std::string s(reinterpret_cast<const char*>(p_), n);
        p_ += n;
        return s;
    }
    std::string rest() { return bytes(left()); }

private:
    const uint8_t* p_;
    const uint8_t* end_;
};

// Seed builders: little-endian fields as the record readers above take them.
inline void put8(std::string& s, int v) { s.push_back(static_cast<char>(v & 0xff)); }
inline void put16(std::string& s, int v) { put8(s, v); put8(s, v >> 8); }
inline void put32(std::string& s, uint32_t v) { put16(s, static_cast<int>(v & 0xffff)); put16(s, static_cast<int>(v >> 16)); }
inline void putRecord(std::string& s, int type, const std::string& payload) {
    put8(s, type);
    put16(s, static_cast<int>(payload.size()));
    s += payload;
}

} // namespace iw2::fuzz
