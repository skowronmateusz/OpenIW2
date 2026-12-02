// Fuzz target: out-of-band (connectionless) packets (docs/spec/net.md sections 4 and 12). The input is a list of
// records (type, u16 length, bytes):
//   0  a datagram the server's connectionless handler gets (getinfo / getstatus / getchallenge / connect ...)
//   1  an infoResponse / statusResponse / anything a LAN browser gets from the server it asked (the second server row
//      or the status of the selected row)
//   2  info-string and tokenizer helpers on the bytes
// Everything runs on the in-process network (MemoryUdp), with no real socket.
#include "fuzz.h"
#include "net/lanbrowser.h"
#include "net/oob.h"
#include "net/udp.h"

using namespace iw2::net;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x20000) return 0;
    MemoryUdp net;
    ConnectionlessServer oob;
    oob.info.players = {{1, 50, "a"}, {2, 999, "b\"c"}};
    oob.info.statusCvars = {{"sv_hostname", "x"}};
    UdpSocket server;
    server.open(0, LanBrowser::kFirstPort);
    LanBrowser browser;
    browser.refresh(0, {NetAddress{0x7f000001, LanBrowser::kFirstPort}});
    // The browser's address, from its getinfo.
    NetAddress browserAddr;
    {
        uint8_t b[2048];
        while (server.receive(b, sizeof b, browserAddr, 0) > 0) {}
    }
    iw2::fuzz::Input in(data, size);
    int64_t now = 10;
    while (!in.empty()) {
        const int type = in.u8() % 3;
        const std::string body = in.bytes(in.u16());
        now += 10;
        if (type == 0) {
            const auto line = parseOutOfBand(reinterpret_cast<const uint8_t*>(body.data()), static_cast<int>(body.size()));
            if (!line) continue;
            oob.time = static_cast<int>(now);
            std::optional<ConnectionlessServer::ConnectRequest> req;
            const auto reply = oob.handle({0x7f000001, 1234}, *line, &req);
            if (reply) makeOutOfBand(*reply);
        } else if (type == 1) {
            server.sendTo(browserAddr, body.data(), static_cast<int>(body.size()));
            browser.poll(now);
            for (int r = 0; r < browser.rowCount(); ++r)
                for (int c = 0; c <= 10; ++c) browser.column(r, c);
            if (browser.rowCount() > 0 && browser.selected < 0) {
                browser.select(0);
                browser.queryStatus(now);
                uint8_t b[2048];
                NetAddress f;
                while (server.receive(b, sizeof b, f, 0) > 0) {}
            }
            for (int r = 0; r < browser.statusCount(); ++r)
                for (int c = 0; c < 4; ++c) browser.statusColumn(r, c);
            browser.sortBy(static_cast<int>(now / 10 % 11));
        } else {
            const auto text = outOfBandText(reinterpret_cast<const uint8_t*>(body.data()), static_cast<int>(body.size()));
            const std::string s = text ? *text : body;
            tokenize(s);
            std::string info = s;
            infoValueForKey(info, "challenge");
            infoSetValueForKey(info, "qport", "123");
            infoValueForKey(info, "qport");
        }
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    auto oobText = [](const std::string& t) { return std::string("\xff\xff\xff\xff", 4) + t; };
    std::vector<std::string> seeds;
    std::string s;
    putRecord(s, 0, oobText("getinfo xxx"));
    putRecord(s, 0, oobText("getstatus"));
    putRecord(s, 0, oobText("getchallenge 0 \"abc\""));
    putRecord(s, 0, oobText("connect \"\\protocol\\118\\challenge\\0\\qport\\5\\name\\p\""));
    seeds.push_back(s);
    s.clear();
    ServerInfo info;
    info.mapname = "mp_fuzz";
    info.players = {{3, 40, "player one"}};
    putRecord(s, 1, oobText(buildInfoResponse(info, "xxx")));
    putRecord(s, 1, oobText(buildStatusResponse(info, "xxx")));
    putRecord(s, 1, oobText("statusResponse\n\\a\\b\\c\n1 2 \"x\"\n\n3\n"));
    seeds.push_back(s);
    s.clear();
    putRecord(s, 2, "connect \"\\a\\b\\\\c\" x \"y");
    putRecord(s, 2, oobText("\\k\\v\\k2"));
    seeds.push_back(s);
    return seeds;
}
