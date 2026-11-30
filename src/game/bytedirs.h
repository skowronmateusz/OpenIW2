// Direction bytes of the 1.3 entity events (docs/spec/net.md section 13): an index into 162 unit vectors (the Quake III Arena
// bytedirs table). The bullet impact events carry the surface normal and the reflected direction this way (MP client 0x4268c0).
#pragma once

#include <array>

namespace iw2::game {

constexpr int kNumByteDirs = 162;
extern const float kByteDirs[kNumByteDirs][3];

// The vector of a direction byte; zero for a byte outside the table.
std::array<float, 3> byteToDir(int b);
// The byte of the table vector closest to `dir` (the largest dot product; 0 when none is positive).
int dirToByte(const std::array<float, 3>& dir);

} // namespace iw2::game
