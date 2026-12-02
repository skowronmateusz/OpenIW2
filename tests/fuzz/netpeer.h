// Message encoding shared by the network fuzz targets: what a server or a client puts around a message body
// (docs/spec/net.md sections 3-6), so that fuzzed bodies reach the parsers behind the netchan, the scrambling and the
// Huffman coder.
#pragma once

#include "net/huffman.h"
#include "net/msg.h"
#include "net/netchan.h"
#include "net/scramble.h"

#include <string>

namespace iw2::fuzz {

// A server's message to a client (Server::transmit): the client's last command number, then the Huffman-coded body
// scrambled with the server-to-client key and the text of that command.
inline void sendServerMessage(net::Netchan& chan, int challenge, int lastClientCommand, const std::string& lastCommandText,
                              const std::string& body) {
    static uint8_t buf[net::kMaxMsgLen + 8];
    std::memcpy(buf, &lastClientCommand, 4);
    const int n = net::Huffman::protocol().compress(reinterpret_cast<const uint8_t*>(body.data()), static_cast<int>(body.size()),
                                                     buf + 4, net::kMaxMsgLen);
    net::scramble(buf + 4, n, net::serverToClientKey(challenge, chan.outgoingSequence()), lastCommandText);
    chan.transmit(buf, n + 4);
    while (chan.hasPendingFragments()) chan.transmitNextFragment();
}

// A client's message to the server (GameClient::transmit): server id, message and command acknowledgements, then the
// Huffman-coded body scrambled with the client-to-server key and the text of the acknowledged server command.
inline void sendClientMessage(net::Netchan& chan, int challenge, int serverId, int messageAck, int commandAck,
                              const std::string& ackedCommandText, const std::string& body) {
    uint8_t buf[net::kMaxPacketLen];
    net::Msg m(buf, sizeof buf);
    m.writeByte(serverId);
    m.writeLong(messageAck);
    m.writeLong(commandAck);
    const int n = net::Huffman::protocol().compress(reinterpret_cast<const uint8_t*>(body.data()),
                                                     static_cast<int>(std::min<size_t>(body.size(), 1000)), buf + m.cursize(),
                                                     m.maxsize() - m.cursize());
    net::scramble(buf + m.cursize(), n, net::clientToServerKey(challenge, serverId, messageAck), ackedCommandText);
    chan.transmit(buf, m.cursize() + n);
}

} // namespace iw2::fuzz
