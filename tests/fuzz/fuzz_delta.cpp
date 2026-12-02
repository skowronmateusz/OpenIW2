// Fuzz target: the delta readers of snapshots and user commands (docs/spec/net.md sections 6-7): the player state, an
// entity state and a client state against a zero or a filled base, a field list, and a run of user commands. What was read
// is written back as a delta (the writers see the decoded values too).
#include "fuzz.h"
#include "net/delta.h"
#include "net/netfields.h"
#include "net/playerstate.h"

using namespace iw2::net;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2 || size > 0x10000) return 0;
    std::vector<uint8_t> buf(data + 2, data + size);
    buf.resize(buf.size() + 1);
    Msg msg(buf.data(), static_cast<int>(buf.size()));
    msg.setCursize(static_cast<int>(size - 2));
    msg.beginReading();
    const int what = data[0] % 5;
    const uint8_t fill = data[1];
    std::vector<uint8_t> from(kPlayerStateSize, fill), to(kPlayerStateSize, 0);
    static uint8_t wbuf[0x20000];
    Msg w(wbuf, sizeof wbuf);
    switch (what) {
    case 0:
        readDeltaPlayerState(msg, fill ? from.data() : nullptr, to.data());
        writeDeltaPlayerState(w, fill ? from.data() : nullptr, to.data());
        break;
    case 1:
        readDeltaStructBody(msg, from.data(), to.data(), kEntityStateSize, kEntityStateFields, 59);
        writeDeltaStruct(w, from.data(), to.data(), false, kEntityStateFields, 59, 5, kEntityNumberBits, false);
        break;
    case 2:
        readDeltaStructBody(msg, from.data(), to.data(), kClientStateSize, kClientStateFields, 22);
        writeDeltaStruct(w, from.data(), to.data(), true, kClientStateFields, 22, 3, kClientNumberBits, true);
        break;
    case 3:
        readDeltaFieldList(msg, from.data(), to.data(), kEntityStateFields, 59);
        writeDeltaFieldList(w, from.data(), to.data(), kEntityStateFields, 59);
        break;
    case 4: {
        UserCmd prev;
        prev.serverTime = fill * 1000;
        for (int i = 0; i < 32 && !msg.overflowed(); ++i) {
            UserCmd cmd;
            readDeltaUsercmd(msg, 0x1234u * fill, prev, cmd);
            writeDeltaUsercmd(w, 0x1234u * fill, prev, cmd);
            prev = cmd;
        }
        usercmdBase(to.data());
        break;
    }
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    std::vector<std::string> seeds;
    std::vector<uint8_t> zero(kPlayerStateSize, 0), ps(kPlayerStateSize, 0);
    for (int i = 0; i < 64; ++i) ps[static_cast<size_t>(i * 7)] = static_cast<uint8_t>(i + 1);
    static uint8_t wbuf[0x20000];
    auto add = [&](int what, int fill, auto write) {
        Msg w(wbuf, sizeof wbuf);
        write(w);
        std::string s;
        s.push_back(static_cast<char>(what));
        s.push_back(static_cast<char>(fill));
        s.append(reinterpret_cast<const char*>(wbuf), static_cast<size_t>(w.cursize()));
        seeds.push_back(s);
    };
    add(0, 0, [&](Msg& w) { writeDeltaPlayerState(w, nullptr, ps.data()); });
    // Entity and client frames as the snapshot carries them: the number goes first, the reader starts after it.
    add(1, 0, [&](Msg& w) { writeDeltaFieldList(w, zero.data(), ps.data(), kEntityStateFields, 59, true); });
    add(1, 0, [&](Msg& w) { w.writeBit0(); w.writeBit1(); w.writeByte(59); for (int i = 0; i < 59; ++i) w.writeBit1(); });
    add(2, 0, [&](Msg& w) { w.writeBit0(); w.writeBit1(); w.writeByte(22); for (int i = 0; i < 22 * 4; ++i) w.writeByte(0x55); });
    add(3, 0, [&](Msg& w) { writeDeltaFieldList(w, zero.data(), ps.data(), kEntityStateFields, 59, true); });
    add(4, 1, [&](Msg& w) {
        UserCmd a, b;
        b.serverTime = 1050;
        b.buttons = 1;
        b.angles[1] = 1000;
        b.forwardmove = 127;
        writeDeltaUsercmd(w, 0x1234u, a, b);
        writeDeltaUsercmd(w, 0x1234u, b, b);
    });
    return seeds;
}
