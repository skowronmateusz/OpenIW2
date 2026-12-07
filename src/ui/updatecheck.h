// "Check for updates" (an OpenIW2 app feature, README "Play"): version parsing and comparison, reading the release JSON of
// the GitHub releases API, and the check itself with an injectable HTTP fetch (so tests never touch the network). The
// request itself (NSURLSession) is in apps/iw2view/updatefetch.mm. Nothing here sends user data.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace iw2::ui {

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

struct ReleaseInfo {
    std::string tag;     // "tag_name"
    std::string htmlUrl; // "html_url"
    bool draft = false, prerelease = false;
};
// Reads the top-level "tag_name" and "html_url" strings (and the draft / prerelease flags) of a release object. nullopt when the
// text is not a JSON object or has no non-empty tag_name.
std::optional<ReleaseInfo> parseRelease(std::string_view json);

constexpr const char* kReleasesApiUrl = "https://api.github.com/repos/skowronmateusz/OpenIW2/releases/latest";
constexpr const char* kReleasesPageUrl = "https://github.com/skowronmateusz/OpenIW2/releases/latest";
constexpr const char* kProjectUrl = "https://github.com/skowronmateusz/OpenIW2";
// The commands of the OpenIW2 options page (lowercase, like the other iw2_ commands).
constexpr const char* kCheckUpdateCommand = "iw2_checkupdate";
constexpr const char* kWebsiteCommand = "iw2_website";
// The cvar of the automatic check at start (default 1).
constexpr const char* kAutoUpdateCvar = "iw2_checkUpdates";

struct HttpResponse {
    int status = 0;    // HTTP status, 0 when the request failed (offline, timeout)
    std::string body;
};
// url, user agent, timeout in seconds; blocking.
using HttpGet = std::function<HttpResponse(const std::string&, const std::string&, double)>;

enum class UpdateStatus { Newer, UpToDate, Error };
struct UpdateResult {
    UpdateStatus status = UpdateStatus::Error;
    std::string version; // the release's version ("0.5.1") when Newer or UpToDate
    std::string error;   // a short reason when Error
};

// "OpenIW2/0.5.0" for a build version (a describe); "OpenIW2" when it has none.
std::string updateUserAgent(const std::string& currentDescribe);
// Asks the API for the latest release and compares it with the build's version (`currentDescribe` is the build's git describe).
// Drafts and prereleases are ignored (the endpoint does not return them either). Never throws.
UpdateResult checkForUpdate(const std::string& currentDescribe, const HttpGet& get, double timeoutSec = 8.0);

} // namespace iw2::ui
