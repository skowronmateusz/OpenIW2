// Fuzz target: the bit message reader and the Huffman coder (docs/spec/net.md sections 2 and 3).
// The input is decoded with the protocol tree, then read field by field as a script chosen by its first bytes; a
// compress / decompress round trip of the raw input must give the input back.
#include "fuzz.h"
#include "net/huffman.h"
#include "net/msg.h"

#include <cstdlib>

using namespace iw2::net;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x8000) return 0;
    static uint8_t out[0x20000];
    const Huffman& h = Huffman::protocol();
    const int n = h.decompress(data, static_cast<int>(size), out, sizeof out);
    if (n < 0 || n > static_cast<int>(sizeof out)) std::abort();

    // Read script: each op byte of the input picks a reader of the decoded message.
    Msg msg(out, sizeof out);
    msg.setCursize(n);
    msg.beginReading();
    iw2::fuzz::Input ops(data, std::min<size_t>(size, 64));
    while (!ops.empty() && !msg.overflowed()) {
        const uint8_t op = ops.u8();
        switch (op % 11) {
        case 0: msg.readBits(1 + (op >> 4) % 32); break;
        case 1: msg.readBit(); break;
        case 2: msg.readByte(); break;
        case 3: msg.readShort(); break;
        case 4: msg.readLong(); break;
        case 5: msg.readInt64(); break;
        case 6: { uint8_t buf[64]; msg.readData(buf, (op >> 4) * 4); break; }
        case 7: msg.readString(); break;
        case 8: msg.readBigString(); break;
        case 9: msg.readStringLine(); break;
        case 10: msg.readAngle16(); break;
        }
    }

    // Round trip of the raw bytes.
    static uint8_t packed[0x20000], back[0x20000];
    const int c = h.compress(data, static_cast<int>(size), packed, sizeof packed);
    const int d = h.decompress(packed, c, back, sizeof back);
    if (d < static_cast<int>(size) || std::memcmp(back, data, size) != 0) std::abort();
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    std::vector<std::string> seeds;
    seeds.push_back("");
    seeds.push_back(std::string("\x02\x03\x04\x07\x08\x09\x0a hello world", 18));
    // A message written with the writer, then Huffman-coded.
    uint8_t buf[256];
    Msg m(buf, sizeof buf);
    m.writeByte(4);
    m.writeLong(12);
    m.writeString("cs 1 \"\\sv_hostname\\fuzz\"");
    m.writeBits(5, 7);
    m.writeAngle16(90.f);
    uint8_t packed[512];
    const int c = Huffman::protocol().compress(buf, m.cursize(), packed, sizeof packed);
    seeds.emplace_back(reinterpret_cast<const char*>(packed), static_cast<size_t>(c));
    std::string all;
    for (int i = 0; i < 256; ++i) all.push_back(static_cast<char>(i));
    seeds.push_back(all);
    return seeds;
}
