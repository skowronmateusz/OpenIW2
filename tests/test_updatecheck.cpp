// "Check for updates" (src/ui/updatecheck.h): version parsing and comparison, the release JSON, the check with a fake fetch (no
// network), and the options page entries.
#include "ui/iw2options.h"
#include "ui/menurun.h"
#include "ui/profile.h"
#include "ui/updatecheck.h"

#include <iostream>

namespace {
int failures = 0;
#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
            ++failures;                                                             \
        }                                                                           \
    } while (0)
using namespace iw2::ui;
int cmp(const char* a, const char* b) { return compareVersions(*parseVersion(a), *parseVersion(b)); }
UpdateResult run(const std::string& cur, int status, const std::string& body, std::string* ua = nullptr, std::string* url = nullptr) {
    return checkForUpdate(cur, [&](const std::string& u, const std::string& agent, double) {
        if (ua) *ua = agent;
        if (url) *url = u;
        return HttpResponse{status, body};
    });
}
} // namespace

int main() {
    // parsing
    CHECK(parseVersion("v0.5.0") && *parseVersion("v0.5.0") == Version({0, 5, 0}));
    CHECK(parseVersion("1.12.3") && *parseVersion("1.12.3") == Version({1, 12, 3}));
    CHECK(parseVersion("0.5.0-3-g1a2b3c4") && *parseVersion("0.5.0-3-g1a2b3c4") == Version({0, 5, 0}));
    CHECK(parseVersion("v0.5.0-dirty") && parseVersion("1.2.3+meta"));
    for (const char* bad : {"", "v", "1.2", "1.2.", "1.2.x", "a.b.c", "1.2.3.4", "1.2.3x", "1a2b3c4", "..", "v-1.2.3", "99999999.1.1"})
        CHECK(!parseVersion(bad));
    // comparison
    CHECK(cmp("0.5.1", "0.5.0") == 1 && cmp("0.5.0", "0.5.0") == 0 && cmp("v0.5.0", "0.5.0") == 0 && cmp("0.4.9", "0.5.0") == -1);
    CHECK(cmp("1.0.0", "0.99.99") == 1 && cmp("0.10.0", "0.9.0") == 1 && cmp("0.5.10", "0.5.9") == 1 && cmp("0.5.0", "0.5.0-3-gabc") == 0);
    CHECK(versionText({0, 5, 1}) == "0.5.1");
    // release JSON
    const std::string json = R"({"url":"https://api.github.com/x","assets":[{"name":"a","tag_name":"nested","k":[1,2,{"a":"b"}]}],
        "tag_name":"v0.5.1","name":"OpenIW2 0.5.1","draft":false,"prerelease":false,"html_url":"https:\/\/github.com\/skowronmateusz\/OpenIW2\/releases\/tag\/v0.5.1","body":"a \"quoted\" {text}"})";
    const auto rel = parseRelease(json);
    CHECK(rel && rel->tag == "v0.5.1" && rel->htmlUrl == "https://github.com/skowronmateusz/OpenIW2/releases/tag/v0.5.1" && !rel->draft && !rel->prerelease);
    CHECK(parseRelease(R"({"tag_name":"v1.0.0","prerelease":true,"draft":true})")->prerelease);
    CHECK(parseRelease(R"({"tag_name":"v1.0.0","draft":true})")->draft);
    CHECK(!parseRelease("") && !parseRelease("[]") && !parseRelease("{}") && !parseRelease(R"({"tag_name":""})") && !parseRelease(R"({"tag_name":5})"));
    CHECK(!parseRelease(R"({"tag_name":"v1.0.0")") && !parseRelease("not json") && !parseRelease(R"({"message":"Not Found"})"));
    // the check, with a fake fetch
    std::string ua, url;
    UpdateResult r = run("0.5.0", 200, R"({"tag_name":"v0.5.1"})", &ua, &url);
    CHECK(r.status == UpdateStatus::Newer && r.version == "0.5.1" && ua == "OpenIW2/0.5.0" && url == kReleasesApiUrl);
    r = run("0.5.0-2-gabc1234", 200, R"({"tag_name":"v0.5.0"})");
    CHECK(r.status == UpdateStatus::UpToDate && r.version == "0.5.0");
    CHECK(run("0.6.0", 200, R"({"tag_name":"v0.5.1"})").status == UpdateStatus::UpToDate);
    CHECK(run("0.5.0", 0, "").status == UpdateStatus::Error && run("0.5.0", 404, "{}").status == UpdateStatus::Error);
    CHECK(run("0.5.0", 200, "garbage").status == UpdateStatus::Error && run("0.5.0", 200, R"({"tag_name":"nightly"})").status == UpdateStatus::Error);
    CHECK(run("0.5.0", 200, R"({"tag_name":"v0.9.0","prerelease":true})").status == UpdateStatus::Error);
    CHECK(run("deadbeef", 200, R"({"tag_name":"v0.5.1"})").status == UpdateStatus::Error); // a build without a version
    CHECK(checkForUpdate("0.5.0", [](const std::string&, const std::string&, double) -> HttpResponse { throw 1; }).status == UpdateStatus::Error);
    CHECK(updateUserAgent("v1.2.3") == "OpenIW2/1.2.3" && updateUserAgent("abc") == "OpenIW2");
    // the option: on by default, archived; no dismissed-version storage
    CHECK(registeredDefault(kAutoUpdateCvar) == "1" && isArchivedCvar(kAutoUpdateCvar));
    // the options page entries (both menu sets)
    for (bool mp : {false, true}) {
        const std::string src = openIw2MenuSource(mp);
        CHECK(src.find(kAutoUpdateCvar) != std::string::npos);
        CHECK(src.find(std::string("exec \"") + kCheckUpdateCommand + "\"") != std::string::npos);
        CHECK(src.find(std::string("exec \"") + kWebsiteCommand + "\"") != std::string::npos);
    }
    return failures ? 1 : 0;
}
