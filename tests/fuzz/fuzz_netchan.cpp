// Fuzz target: netchan sequencing and fragment reassembly (docs/spec/net.md section 4) on both sides. The input is a
// list of packets (u16 length, bytes); each goes through Netchan::process into a buffer of the size the server or the
// client gives it.
#include "fuzz.h"
#include "net/netchan.h"

#include <cstdlib>

using namespace iw2::net;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    iw2::fuzz::Input in(data, size);
    const bool server = (in.u8() & 1) != 0;
    Netchan chan(server ? NetSide::Server : NetSide::Client, 0, [](const uint8_t*, int) {});
    // Receive buffers as the server (one datagram + 64) and the client (a whole message + 16) give them.
    const int cap = server ? kMaxPacketLen + 64 : kMaxMsgLen + 16;
    std::vector<uint8_t> buf(static_cast<size_t>(cap));
    for (int packets = 0; !in.empty() && packets < 256; ++packets) {
        const std::string p = in.bytes(in.u16() % (kMaxPacketLen + 1));
        std::memcpy(buf.data(), p.data(), p.size());
        Msg msg(buf.data(), cap);
        msg.setCursize(static_cast<int>(p.size()));
        if (chan.process(msg)) {
            if (msg.cursize() < 0 || msg.cursize() > cap || msg.readcount() > msg.cursize()) std::abort();
            uint8_t sink[64];
            msg.readData(sink, std::min(64, msg.cursize() - msg.readcount()));
        }
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::vector<std::string> seeds;
    for (int server = 0; server < 2; ++server) {
        // The packets a peer's netchan sends for a short and a long (fragmented) message.
        std::string s;
        put8(s, server);
        Netchan out(server ? NetSide::Client : NetSide::Server, 7, [&](const uint8_t* d, int n) {
            put16(s, n);
            s.append(reinterpret_cast<const char*>(d), static_cast<size_t>(n));
        });
        std::vector<uint8_t> msg(3000);
        for (size_t i = 0; i < msg.size(); ++i) msg[i] = static_cast<uint8_t>(i * 31);
        out.transmit(msg.data(), 20);
        out.transmit(msg.data(), static_cast<int>(msg.size()));
        while (out.hasPendingFragments()) out.transmitNextFragment();
        out.transmit(msg.data(), 1300);  // exactly one fragment long: an empty last fragment follows
        while (out.hasPendingFragments()) out.transmitNextFragment();
        seeds.push_back(s);
    }
    return seeds;
}
