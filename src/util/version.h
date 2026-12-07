// OpenIW2 release versions (MAJOR.MINOR.PATCH): parsed from the build's git describe and from release tags. One parser for
// "Check for updates" (ui/updatecheck.h) and the network version gate (net/version.h, docs/spec/net.md section 5).
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace iw2::util {

struct Version {
    int major = 0, minor = 0, patch = 0;
    bool operator==(const Version& o) const { return major == o.major && minor == o.minor && patch == o.patch; }
};

// "v0.5.0", "0.5.0", and a git describe such as "0.5.0-3-g1a2b3c4" or "0.5.0-dirty" (the numbers before the first '-' or '+').
// Needs exactly three dot-separated numbers; anything else (empty, "1.2", "1.2.x", "1.2.3.4", a bare commit id) gives nullopt.
std::optional<Version> parseVersion(std::string_view text);
// -1 older, 0 equal, 1 newer.
int compareVersions(const Version& a, const Version& b);
std::string versionText(const Version& v); // "0.5.0"

} // namespace iw2::util
