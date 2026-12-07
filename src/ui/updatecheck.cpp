#include "ui/updatecheck.h"

#include <cctype>

namespace iw2::ui {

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

namespace {
struct Json {
    std::string_view s;
    size_t i = 0;
    void ws() { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; }
    bool str(std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\') {
                if (++i >= s.size()) return false;
                switch (s[i]) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': // keep the escape as is; the fields we read are ASCII
                    out += "\\u";
                    break;
                default: out += s[i]; break;
                }
            } else out += s[i];
            ++i;
        }
        if (i >= s.size()) return false;
        ++i;
        return true;
    }
    // Skips one value of any type.
    bool skip() {
        ws();
        if (i >= s.size()) return false;
        if (s[i] == '"') { std::string tmp; return str(tmp); }
        if (s[i] == '{' || s[i] == '[') {
            const char open = s[i], close = open == '{' ? '}' : ']';
            ++i;
            ws();
            if (i < s.size() && s[i] == close) { ++i; return true; }
            for (;;) {
                if (open == '{') {
                    std::string k;
                    ws();
                    if (!str(k)) return false;
                    ws();
                    if (i >= s.size() || s[i] != ':') return false;
                    ++i;
                }
                if (!skip()) return false;
                ws();
                if (i < s.size() && s[i] == ',') { ++i; continue; }
                if (i < s.size() && s[i] == close) { ++i; return true; }
                return false;
            }
        }
        const size_t st = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
        return i > st;
    }
};
} // namespace

std::optional<ReleaseInfo> parseRelease(std::string_view json) {
    Json p{json};
    p.ws();
    if (p.i >= json.size() || json[p.i] != '{') return std::nullopt;
    ++p.i;
    ReleaseInfo r;
    p.ws();
    if (p.i < json.size() && json[p.i] == '}') return std::nullopt;
    for (;;) {
        std::string key;
        p.ws();
        if (!p.str(key)) return std::nullopt;
        p.ws();
        if (p.i >= json.size() || json[p.i] != ':') return std::nullopt;
        ++p.i;
        p.ws();
        if (key == "tag_name" || key == "html_url") {
            std::string v;
            if (p.i < json.size() && json[p.i] == '"') {
                if (!p.str(v)) return std::nullopt;
                (key == "tag_name" ? r.tag : r.htmlUrl) = v;
            } else if (!p.skip()) return std::nullopt;
        } else if (key == "draft" || key == "prerelease") {
            const size_t st = p.i;
            if (!p.skip()) return std::nullopt;
            (key == "draft" ? r.draft : r.prerelease) = json.substr(st, 4) == "true";
        } else if (!p.skip()) return std::nullopt;
        p.ws();
        if (p.i < json.size() && json[p.i] == ',') { ++p.i; continue; }
        if (p.i < json.size() && json[p.i] == '}') break;
        return std::nullopt;
    }
    if (r.tag.empty()) return std::nullopt;
    return r;
}

std::string updateUserAgent(const std::string& currentDescribe) {
    const auto v = parseVersion(currentDescribe);
    return v ? "OpenIW2/" + versionText(*v) : std::string("OpenIW2");
}

UpdateResult checkForUpdate(const std::string& currentDescribe, const HttpGet& get, double timeoutSec) {
    UpdateResult res;
    const auto cur = parseVersion(currentDescribe);
    if (!cur) { res.error = "this build has no version number"; return res; }
    HttpResponse resp;
    try {
        resp = get(kReleasesApiUrl, updateUserAgent(currentDescribe), timeoutSec);
    } catch (...) {
        res.error = "the request failed";
        return res;
    }
    if (resp.status == 0) { res.error = "no connection"; return res; }
    if (resp.status != 200) { res.error = "the server answered " + std::to_string(resp.status); return res; }
    const auto rel = parseRelease(resp.body);
    if (!rel) { res.error = "unreadable answer"; return res; }
    if (rel->draft || rel->prerelease) { res.error = "no release found"; return res; }
    const auto latest = parseVersion(rel->tag);
    if (!latest) { res.error = "unreadable version \"" + rel->tag + "\""; return res; }
    res.version = versionText(*latest);
    res.status = compareVersions(*latest, *cur) > 0 ? UpdateStatus::Newer : UpdateStatus::UpToDate;
    return res;
}

} // namespace iw2::ui
