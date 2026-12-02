// Fuzz target: the game client's handling of what a server sends (docs/spec/net.md sections 4-10): the handshake
// answers, gamestate and configstrings, server commands (`d` / `x` / `y` / `z` updates, `w` drops) and delta snapshots.
// A GameClient connects over the in-process network (MemoryUdp) to a fake server that this target drives. The input is a
// list of records (type, u16 length, bytes):
//   0  a raw datagram from the server's address
//   1  a connectionless packet (the 0xffffffff header is added)
//   2  a server message body (Huffman-coded, scrambled and sent through a netchan as a server does, fragmented if long)
//   3  client actions: per byte, a user command, a reliable command, or time passing
// After every record the client polls, and the snapshot accessors run.
#include "fuzz.h"
#include "net/gameclient.h"
#include "net/netfields.h"
#include "net/oob.h"
#include "net/playerstate.h"
#include "netpeer.h"

using namespace iw2::net;

namespace {
constexpr int kChallenge = 4321;
constexpr uint16_t kServerPort = 28960;

void drain(UdpSocket& s, NetAddress* from = nullptr) {
    uint8_t b[0x20000];
    NetAddress f;
    while (s.receive(b, sizeof b, f, 0) > 0)
        if (from) *from = f;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x40000) return 0;
    MemoryUdp net;
    UdpSocket server;
    server.open(0, kServerPort);
    GameClient client;
    int64_t now = 1000;
    client.connect(NetAddress{0x7f000001, kServerPort}, now);
    client.poll(now);
    NetAddress clientAddr;
    drain(server, &clientAddr);
    auto oob = [&](const std::string& text) {
        const auto p = makeOutOfBand(text);
        server.sendTo(clientAddr, p.data(), static_cast<int>(p.size()));
    };
    // The handshake: challenge, connect, the netchan.
    oob("challengeResponse " + std::to_string(kChallenge));
    client.poll(now);
    drain(server);
    oob("connectResponse");
    client.poll(now);
    Netchan chan(NetSide::Server, 0, [&](const uint8_t* d, int n) { server.sendTo(clientAddr, d, n); });

    iw2::fuzz::Input in(data, size);
    while (!in.empty() && client.state() != ClientState::Disconnected) {
        const int type = in.u8() % 4;
        const std::string body = in.bytes(in.u16());
        if (type == 0) {
            server.sendTo(clientAddr, body.data(), static_cast<int>(body.size()));
        } else if (type == 1) {
            oob(body);
        } else if (type == 2) {
            iw2::fuzz::sendServerMessage(chan, kChallenge, 0, std::string(), body);
        } else {
            for (const char ch : body) {
                const uint8_t b = static_cast<uint8_t>(ch);
                if (b < 0x80) {
                    UserCmd cmd;
                    cmd.serverTime = client.commandTime(now);
                    cmd.buttons = b & 7;
                    cmd.forwardmove = static_cast<int8_t>(b * 3);
                    client.sendCommand(cmd, now);
                } else if (b < 0xc0) {
                    client.addReliableCommand("say " + std::to_string(b));
                } else {
                    now += (b & 0x3f) * 50;
                }
            }
        }
        now += 1;
        client.poll(now);
        drain(server);
        client.takeServerCommands();
        const ClientSnapshot *a = nullptr, *b = nullptr;
        float frac = 0;
        client.interpolation(client.renderTime(now) + 0.5, a, b, frac);
        client.snapshotsFrom(client.renderTime(now));
        client.snapshotIntervalMs();
        client.commandsAfter(0);
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    // A gamestate: two configstrings and a baseline, then the end mark, client number and checksum feed.
    uint8_t buf[0x4000];
    auto body = [&](const Msg& m) { return std::string(reinterpret_cast<const char*>(buf), static_cast<size_t>(m.cursize())); };
    Msg gs(buf, sizeof buf);
    gs.writeByte(4);  // a server command first
    gs.writeLong(1);
    gs.writeString("d 20 hello");
    gs.writeByte(1);
    gs.writeLong(1);
    gs.writeByte(2);
    gs.writeShort(0);
    gs.writeBigString("\\g_gametype\\dm\\mapname\\mp_fuzz");
    gs.writeByte(2);
    gs.writeShort(1);
    gs.writeBigString("\\sv_serverid\\42");
    gs.writeByte(3);
    gs.writeBits(5, kEntityNumberBits);
    gs.writeBit0();
    gs.writeBit1();
    gs.writeByte(3);
    gs.writeBit1(); gs.writeBit1(); gs.writeBits(7, 3); gs.writeBits(1, 8);
    gs.writeBit0();
    gs.writeBit0();
    gs.writeByte(7);
    gs.writeLong(0);
    gs.writeLong(77);
    const std::string gamestate = body(gs);

    // Snapshots: a full one, then a delta from it with one entity changed and one client.
    std::vector<uint8_t> zero(kPlayerStateSize, 0), ps(kPlayerStateSize, 0);
    ps[8] = 1;
    ps[20] = 100;
    Msg s1(buf, sizeof buf);
    s1.writeByte(6);
    s1.writeLong(1050);
    s1.writeByte(0);
    s1.writeByte(4);
    writeDeltaPlayerState(s1, nullptr, ps.data());
    s1.writeBits(5, kEntityNumberBits);
    s1.writeBit0();
    s1.writeBit0();
    s1.writeBits(kEntityListEnd, kEntityNumberBits);
    s1.writeBit1();
    s1.writeBits(2, kClientNumberBits);
    s1.writeBit0();
    s1.writeBit1();
    s1.writeByte(0);
    s1.writeBit0();
    s1.writeByte(7);
    const std::string snap1 = body(s1);
    Msg s2(buf, sizeof buf);
    s2.writeByte(6);
    s2.writeLong(1100);
    s2.writeByte(1);
    s2.writeByte(4);
    writeDeltaPlayerState(s2, ps.data(), ps.data());
    s2.writeBits(5, kEntityNumberBits);
    s2.writeBit1();  // removed
    s2.writeBits(kEntityListEnd, kEntityNumberBits);
    s2.writeBit0();
    s2.writeByte(4);
    s2.writeLong(2);
    s2.writeString("x 30 part");
    s2.writeByte(4);
    s2.writeLong(3);
    s2.writeString("z 30 end");
    s2.writeByte(7);
    const std::string snap2 = body(s2);

    std::string s;
    putRecord(s, 2, gamestate);
    putRecord(s, 2, snap1);
    putRecord(s, 3, std::string("\x01\x02\x81\xc1\x03", 5));
    putRecord(s, 2, snap2);
    seeds.push_back(s);
    s.clear();
    // A long gamestate (fragmented).
    Msg big(buf, sizeof buf);
    big.writeByte(1);
    big.writeLong(0);
    for (int i = 0; i < 40; ++i) {
        big.writeByte(2);
        big.writeShort(100 + i);
        big.writeBigString(std::string(60, static_cast<char>('a' + i % 26)));
    }
    big.writeByte(7);
    big.writeLong(0);
    big.writeLong(0);
    putRecord(s, 2, body(big));
    putRecord(s, 2, snap1);
    seeds.push_back(s);
    s.clear();
    putRecord(s, 2, gamestate);
    Msg w(buf, sizeof buf);
    w.writeByte(4);
    w.writeLong(5);
    w.writeString("w \"EXE_PLAYERKICKED\" PB");
    putRecord(s, 2, body(w));
    seeds.push_back(s);
    s.clear();
    putRecord(s, 1, "error\nEXE_SERVERISFULL");
    seeds.push_back(s);
    s.clear();
    std::string raw;
    put32(raw, 0x80000001u);
    put32(raw, 0);
    put16(raw, 0);
    putRecord(s, 0, raw);
    seeds.push_back(s);
    return seeds;
}
