// OpenIW2 release versions (util/version.h).
#include "util/version.h"

#include <cctype>

namespace iw2::util {

std::optional<Version> parseVersion(std::string_view t) {
    if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.remove_prefix(1);
    int parts[3] = {0, 0, 0};
    size_t i = 0;
    for (int p = 0; p < 3; ++p) {
        size_t start = i;
        long v = 0;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) {
            v = v * 10 + (t[i] - '0');
            if (v > 1000000) return std::nullopt;
            ++i;
        }
        if (i == start) return std::nullopt;
        parts[p] = int(v);
        if (p < 2) {
            if (i >= t.size() || t[i] != '.') return std::nullopt;
            ++i;
        }
    }
    if (i < t.size() && t[i] != '-' && t[i] != '+') return std::nullopt;
    return Version{parts[0], parts[1], parts[2]};
}

int compareVersions(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

std::string versionText(const Version& v) { return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch); }

} // namespace iw2::util
