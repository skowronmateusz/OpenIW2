// The version gate, implemented from the spec (docs/spec/net.md section 5 "Version gate", an OpenIW2 extension).
#include "net/version.h"

#include "net/oob.h"
#include "util/log.h"
#include "util/version.h"

namespace iw2::net {

std::string releaseVersion(const std::string& describe) {
    const auto v = util::parseVersion(describe);
    return v ? util::versionText(*v) : std::string();
}

std::string buildRelease() { return releaseVersion(log::buildVersion()); }

std::string versionRejection(const std::string& serverRelease, const std::string& userinfo, bool allowAny) {
    if (allowAny || serverRelease.empty()) return {};
    const std::string client = releaseVersion(infoValueForKey(userinfo, kVersionKey));
    if (client == serverRelease) return {};
    return "Server runs OpenIW2 " + serverRelease + ", you have " + (client.empty() ? std::string("an unknown version") : client) +
           ". Download the matching version.";
}

} // namespace iw2::net
