// Fuzz target: console and config text (docs/spec/dedicated.md, docs/spec/profile.md): the dedicated server's command
// line handling (';' / newline splitting, quoting, set / seta / exec / map / map_rotate / kick / status / say ... and
// rcon), with `exec` of any file returning the input again (nested exec), and the profile config parser. The first byte
// picks the console (even) or the profile config (odd).
#include "fuzz.h"
#include "net/svconsole.h"
#include "ui/profile.h"

using namespace iw2;

namespace {
class FakeHost : public net::ConsoleHost {
public:
    std::string file;
    bool running() const override { return true; }
    std::string mapName() const override { return "mp_fuzz"; }
    bool loadMap(const std::string& map) override { return map.size() < 32 && maps_++ < 64; }
    void restartMap(bool) override {}
    std::vector<net::ConsoleClient> clients() override {
        std::vector<net::ConsoleClient> c(2);
        c[0].num = 0; c[0].name = "^1one"; c[0].userinfo = "\\name\\one";
        c[1].num = 5; c[1].name = "two"; c[1].bot = true;
        return c;
    }
    void kick(int, const std::string&) override {}
    void serverCommand(int, const std::string&) override {}
    bool readFile(const std::string&, std::string& out) override { out = file; return true; }
    void quit() override {}

private:
    int maps_ = 0;
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 0x10000) return 0;
    const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
    if (data[0] & 1) {
        for (const auto& [k, v] : ui::parseConfig(text)) ui::isArchivedCvar(k);
        return 0;
    }
    FakeHost host;
    host.file = text;
    net::ServerConsole console(host);
    std::string printed;
    console.print = [&](const std::string& s) { if (printed.size() < 0x10000) printed += s; };
    console.setCvar("rcon_password", "pw");
    console.execute(text);
    console.rcon("rcon pw " + text.substr(0, 1000), "127.0.0.1:1", 1000);
    console.mapRotate();
    console.serverInfo();
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    return {
        std::string("\0", 1) + "set sv_hostname \"fuzz ^1server\"; seta g_gametype tdm\nsets x y\n"
                               "set sv_mapRotation \"gametype dm map mp_a map mp_b gametype sd map mp_c\"\nmap_rotate\n"
                               "status\nserverinfo\nkick one\nclientkick 5\nsay hi\ntell 0 hi\nexec other\nmap mp_fuzz\n"
                               "fast_restart\nmap_restart\n// comment\nvstr x\n",
        std::string("\1", 1) + "// generated\nbind TAB \"+scores\"\nseta name \"player\"\nseta sensitivity \"5\"\nunbindall\n"
                               "seta \"cl_quoted\" \"a;b\"\nset nonarchived 1\n",
    };
}
