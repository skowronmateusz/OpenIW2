// The version gate (an OpenIW2 extension, docs/spec/net.md section 5 "Version gate"): a server admits only clients of
// the same OpenIW2 release. The client names its release in the connect userinfo, the server compares it before it looks
// for a slot and reports its own release in getinfo / getstatus.
#pragma once

#include <string>

namespace iw2::net {

// The userinfo key of the client's release, and the getinfo / getstatus key of the server's.
constexpr const char* kVersionKey = "openiw2";

// "MAJOR.MINOR.PATCH" of a `git describe` or a tag, by the shared parser (util/version.h: an optional 'v', three numbers,
// any '-' / '+' suffix dropped). Anything else (a bare commit hash, "") is unknown: "".
std::string releaseVersion(const std::string& describe);

// The release of this build (from the build's single version source, util/log.h buildVersion()); "" when unknown.
std::string buildRelease();

// The connect check: "" admits, else the plain-text rejection the client shows. serverRelease "" turns the check off
// (a build without a release tag cannot name the release to compare); allowAny is sv_allowAnyVersion.
std::string versionRejection(const std::string& serverRelease, const std::string& userinfo, bool allowAny);

} // namespace iw2::net
