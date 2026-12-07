// Fuzz target: the server's handling of what clients send (docs/spec/net.md sections 4-7): connectionless requests,
// client commands and user commands (parseClientMessage / parseMove), the netchan, and the gamestate and snapshots it
// sends back. A Server runs over the in-process network (MemoryUdp) with a small fake game; a fake client that this
// target drives connects first. The input is a list of records (type, u16 length, bytes):
//   0  a raw datagram from the client's address
//   1  a connectionless packet (the 0xffffffff header is added)
//   2  a client message: first byte 0 = the server's current id, else that byte; then a u32 message acknowledgement and
//      the body (Huffman-coded, scrambled and sent through a netchan as a client does)
//   3  time passing (first byte * 10 ms)
// After every record the server polls (game frames, snapshots, timeouts).
#include "fuzz.h"
#include "net/delta.h"
#include "net/netfields.h"
#include "net/oob.h"
#include "net/server.h"
#include "netpeer.h"

using namespace iw2::net;

namespace {
constexpr uint16_t kServerPort = 28960;
constexpr int kQport = 777;

class FakeGame : public ServerGame {
public:
    std::map<int, std::string> configstrings() override {
        return {{0, "\\g_gametype\\dm\\mapname\\mp_fuzz\\sv_maxclients\\8"}, {1, "\\sv_serverid\\17"}, {20, "fuzz"}};
    }
    std::map<int, std::vector<uint8_t>> baselines() override {
        std::vector<uint8_t> e(kEntityStateSize, 0);
        e[4] = 1;
        return {{3, e}};
    }
    bool clientConnect(int, const std::string& userinfo) override { infoValueForKey(userinfo, "name"); return true; }
    void clientBegin(int) override {}
    void clientCommand(int, const std::string& text) override { tokenize(text); }
    void clientThink(int, const UserCmd& cmd) override { lastCmd = cmd; }
    void clientDisconnect(int) override {}
    void runFrame(int frameMs) override { time_ += frameMs; }
    int serverTime() const override { return time_; }
    SnapshotView snapshot(int slot) override {
        SnapshotView v;
        v.serverTime = time_;
        v.ps.assign(kPlayerStateSize, 0);
        std::memcpy(v.ps.data() + 8, &lastCmd.serverTime, 4);
        std::vector<uint8_t> e(kEntityStateSize, 0);
        e[4] = static_cast<uint8_t>(time_ / 50);
        v.entities[3] = e;
        v.entities[slot] = e;
        v.clients[slot].assign(kClientStateSize, 1);
        return v;
    }
    UserCmd lastCmd;

private:
    int time_ = 0;
};

void drain(UdpSocket& s, std::string* oobText = nullptr) {
    uint8_t b[0x20000];
    NetAddress f;
    for (int n; (n = s.receive(b, sizeof b, f, 0)) > 0;)
        if (oobText)
            if (auto t = outOfBandText(b, n)) *oobText = *t;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x40000) return 0;
    MemoryUdp net;
    FakeGame game;
    Server server(game, 7);
    server.maxClients = 4;
    server.frameMs = 50;
    if (!server.open(kServerPort)) return 0;
    server.newMap(17);
    UdpSocket client;
    client.open(0, 0);
    const NetAddress serverAddr{0x7f000001, kServerPort};
    auto oob = [&](const std::string& text) {
        const auto p = makeOutOfBand(text);
        client.sendTo(serverAddr, p.data(), static_cast<int>(p.size()));
    };
    int64_t now = 1000;
    // The handshake: getchallenge, connect with that challenge.
    oob("getchallenge 0 \"fuzz\"");
    server.poll(now, 0);
    std::string reply;
    drain(client, &reply);
    const auto tok = tokenize(reply);
    const int challenge = tok.size() > 1 ? std::atoi(tok[1].c_str()) : 0;
    std::string info;
    infoSetValueForKey(info, "protocol", std::to_string(kProtocolVersion));
    infoSetValueForKey(info, "challenge", std::to_string(challenge));
    infoSetValueForKey(info, "qport", std::to_string(kQport));
    infoSetValueForKey(info, "name", "fuzz");
    infoSetValueForKey(info, kVersionKey, buildRelease()); // past the version gate (docs/spec/net.md section 5)
    infoSetValueForKey(info, "rate", "25000");
    infoSetValueForKey(info, "snaps", "20");
    oob("connect \"" + info + "\"");
    server.poll(now, 0);
    drain(client);
    Netchan chan(NetSide::Client, kQport, [&](const uint8_t* d, int n) { client.sendTo(serverAddr, d, n); });
    // The client acknowledges message 1 so that the server sends the gamestate.
    iw2::fuzz::sendClientMessage(chan, challenge, server.serverId, 1, 0, std::string(), std::string("\x03", 1));
    server.poll(now, 0);
    drain(client);

    iw2::fuzz::Input in(data, size);
    while (!in.empty()) {
        const int type = in.u8() % 4;
        if (type == 0) {
            const std::string body = in.bytes(in.u16());
            client.sendTo(serverAddr, body.data(), static_cast<int>(body.size()));
        } else if (type == 1) {
            oob(in.bytes(in.u16()));
        } else if (type == 2) {
            const size_t len = in.u16();
            const int sid = in.u8();
            const int ack = static_cast<int>(in.u32());
            iw2::fuzz::sendClientMessage(chan, challenge, sid ? sid : server.serverId, ack, 0, std::string(), in.bytes(len));
        } else {
            now += in.u8() * 10;
        }
        now += 1;
        server.poll(now, 0);
        drain(client);
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    uint8_t buf[2048];
    auto clientMessage = [&](std::string& s, int ack, const Msg& m) {
        put8(s, 2);
        put16(s, m.cursize());
        put8(s, 0);
        put32(s, static_cast<uint32_t>(ack));
        s.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(m.cursize()));
    };
    // Reliable commands, then user commands with and without a delta.
    std::string s;
    {
        Msg m(buf, sizeof buf);
        m.writeBits(2, 3);
        m.writeLong(1);
        m.writeString("userinfo \"\\name\\renamed\\rate\\90000\\snaps\\60\"");
        m.writeBits(2, 3);
        m.writeLong(2);
        m.writeString("say hello");
        m.writeBits(1, 3);
        m.writeByte(2);
        UserCmd a, b;
        b.serverTime = 60;
        b.buttons = 1;
        b.forwardmove = 127;
        writeDeltaUsercmd(m, 0, a, b);
        a = b;
        b.serverTime = 70;
        writeDeltaUsercmd(m, 0, a, b);
        m.writeBits(3, 3);
        clientMessage(s, 2, m);
    }
    put8(s, 3);
    put16(s, 1);
    put8(s, 5);
    {
        Msg m(buf, sizeof buf);
        m.writeBits(0, 3);
        m.writeByte(1);
        UserCmd a, b;
        b.serverTime = 120;
        writeDeltaUsercmd(m, 0, a, b);
        m.writeBits(3, 3);
        clientMessage(s, 3, m);
    }
    seeds.push_back(s);
    s.clear();
    {
        Msg m(buf, sizeof buf);
        m.writeBits(2, 3);
        m.writeLong(1);
        m.writeString("disconnect");
        m.writeBits(3, 3);
        clientMessage(s, 2, m);
    }
    seeds.push_back(s);
    s.clear();
    putRecord(s, 1, "getinfo abc");
    putRecord(s, 1, "getstatus");
    putRecord(s, 1, "connect \"\\protocol\\118\\challenge\\1\\qport\\778\"");
    putRecord(s, 1, "rcon x status");
    seeds.push_back(s);
    s.clear();
    std::string raw;
    put32(raw, 0x80000002u);
    put16(raw, kQport);
    put32(raw, 0);
    put16(raw, 1300);
    raw += std::string(1300, 'q');
    putRecord(s, 0, raw);
    seeds.push_back(s);
    return seeds;
}
