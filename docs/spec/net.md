# Multiplayer network protocol (patch 1.3)

Scope: the wire format that a patch 1.3 multiplayer client and server exchange over UDP: message bit-streams, the
Huffman coder, the netchan (sequencing, fragmentation, qport), connectionless (out-of-band) packets, the protocol
number, and the structure of the delta coders for user commands and entity / player state.

Sources: VAs in the 1.3 Linux dedicated server (written as `0x80…`) and VAs in the patch 1.3 MP executable (the
client, written as `MP 0x4…`). Function names are descriptive labels chosen for this document. Behaviour marked
"observed" was checked end to end against a running 1.3 dedicated server with `tools/iw2netclient` (section 9). Statements without an address are marked `TODO(spec)`.

openiw2 decision: our server runs without CD-key authorisation (LAN / open mode). It never contacts an authorize
server, never sends heartbeats to a master by default, and does not implement PunkBuster. Where the original does
something else, both behaviours are described below.

## 1. Byte order and basic numbers

- All multi-byte integers on the wire are little-endian. The short / long helpers used by the message writer and
  reader (0x806b1b8, 0x806b1cc) are identity functions on the i386 build.
- Protocol version: **118** (0x76). The connect handler (0x808e2aa) compares the userinfo key `protocol` against
  0x76 at 0x808e346, and the info reply (0x809537c) advertises the same constant. The human-readable version string
  sent with the rejection is `1.3` (0x8149eb7).
- Default UDP port: 28960 (`net_port` cvar default 0x7120, registered at 0x80d59bb).

## 2. Message buffer (msg)

A message is a byte buffer with six pieces of state (0x8067bd8 initialises it, 0x8067c1c resets reading):
`overflowed` flag, `data` pointer, `maxsize`, `cursize` (bytes written), `readcount` (bytes consumed) and `bit`
(a bit cursor counted in bits from the start of `data`).

The format is **mixed**: whole bytes and loose bits live in the same byte stream.

- Whole values (byte 0x806800c, short 0x806809a, long 0x80680ea, 64-bit 0x8068138, raw data 0x8068044) are appended
  at `cursize`. A write that does not fit sets `overflowed` and writes nothing.
- Bits (0x8067c62 for N bits, 0x8067d28 for a zero bit, 0x8067d86 for a one bit) are packed least significant bit
  first into a "bit byte". When `bit` is at a multiple of 8, a fresh byte is appended at `cursize` (initialised to 0)
  and `bit` is moved to the start of that byte; otherwise the next bit goes into the bit byte that was started
  earlier, even if whole bytes were appended after it. The value is written least significant bit first.
- The N-bit writer refuses (sets `overflowed`) when fewer than 4 bytes are free, whatever N is. The single-bit
  writers overflow only when the buffer is completely full.
- Reading mirrors writing: whole values are taken at `readcount`; a bit read at a multiple of 8 takes the byte at
  `readcount` as the new bit byte and advances `readcount`. Reading past `cursize` sets `overflowed` and returns -1
  (bits, byte, short, long; 0x8067e20, 0x8067ece, 0x80683a8, 0x80683f2, 0x8068450), 0 for 64-bit (0x80684ac) and fills
  the destination with 0xFF for raw data (0x80686ac). Shorts are sign-extended.
- Bit length of a written message: `cursize * 8 - ((8 - bit) & 7)` (0x8067c3e).
- Angles: an 8-bit angle is `round(a * 256 / 360) & 255` (0x806831c); a 16-bit angle is `round(a * 65536 / 360)`
  (0x8068366), read back as `value * 360 / 65536` (0x8068688).

Strings (0x80681a4, readers 0x8068522, 0x806858c, 0x8068606):
- Written as the bytes followed by a zero byte. Strings of 1024 characters or more are replaced by an empty string
  with a warning. On write and on read the byte 0x92 is replaced by an apostrophe (0x80b7edc). A second writer
  (0x8068256) does the same with an 8192-character limit.
- The plain reader stops at a zero byte or at the end of data (1024-character buffer). The "big" reader (8192) and the
  "line" reader (1024) also turn `%` into `.`; the line reader additionally stops at a newline.

## 3. Huffman coder

The game messages (not the connectionless ones) are compressed with a Huffman code over bytes.

### Tree

- The tree is built at start-up (0x806b12c) by the adaptive (FGK-style) Huffman algorithm of 0x80665ce: starting from
  a tree with only the "not yet transmitted" (NYT, symbol 256) leaf, every byte value v = 0, 1, …, 255 is inserted
  `freq[v]` times, in that order, where `freq` is a fixed table of 256 counts at 0x8142d00 (all counts are positive).
  The patch 1.3 MP executable holds the same 256 counts at VA 0x59cb58 and builds its tree the same way; the
  counts are identical to the public `msg_hData` table in Quake III Arena's GPL source (code/qcommon/msg.c).
  The same procedure feeds two identical tree instances (compressor and decompressor); after the start-up the trees
  are never modified again, so in practice the code is static.
- Adaptive insertion, as implemented: nodes carry a weight and sit in a list ordered by weight; nodes of equal weight
  form a block with a shared "leader" pointer. A new symbol splits the NYT leaf into an internal node (left child:
  the NYT leaf, right child: the new leaf, both weight 1). Incrementing a node first swaps it with the leader of its
  block (unless the leader is its own parent), then raises its weight, then continues with its parent; after the
  parent step, if the parent became the node's list predecessor they are swapped in the list as well. Leader
  pointers are recycled through a free list. These ordering rules decide the final shape and must be reproduced
  exactly; the reference values in `tests/test_net.cpp` pin the result (hash of all 256 codes).
- Resulting code lengths range from 2 bits (byte 0) to 11 bits.

### Bit order and framing

- A symbol's code is the path from the root to its leaf, 0 = left child, 1 = right child (0x8066926), written to the
  output least significant bit first within each byte (0x8066210).
- Compressing a buffer (0x8067f4e) writes the codes of all input bytes back to back and returns
  `(bits + 7) / 8` bytes. There is no length prefix and no end marker.
- Decompressing (0x8067fa2) decodes symbols while the bit position is below `8 * inputLength`. Because the padding
  bits of the last byte are decoded too, the output can end with a few extra bytes; the message parser stops at its
  own end-of-message marker first, so they are harmless. Decoding a leaf for symbol 256 yields byte 0.
- Reading past the end of the input inside one code is not guarded in the original; openiw2 treats missing bits as 0.

The general adaptive compress/decompress pair with a two-byte length header (0x8066cf8, 0x8066a4e) is also present but
has no direct callers in the server; it is not part of this protocol. `TODO(spec)` whether the client uses it.

## 4. Netchan (sequenced packets)

Constants: maximum message length 0x20000 bytes (131072), fragment size 1300 bytes (0x514), packet buffer 1400 bytes.

Per-channel state (set up by 0x806b9d0): socket side (client or server), remote address, qport, outgoing sequence
(starts at 1), incoming sequence (starts at 0), dropped count, fragment reassembly sequence / length / buffer, and the
pending outgoing fragment buffer with its length and send offset.

### Packet layout

```
int32  sequence           bit 31 set = this packet carries a fragment
int16  qport              only on packets sent by a client (socket side 0)
-- if fragment bit set --
int32  fragmentStart      byte offset of this piece in the whole message (32-bit in this game)
int16  fragmentLength     0..1300
--
bytes  payload
```

### Sending (0x806bc6c, 0x806ba4c)

- A message shorter than 1300 bytes goes out in one packet with the current outgoing sequence, after which the
  sequence is incremented.
- A message of 1300 bytes or more is copied to the fragment buffer and sent in pieces of up to 1300 bytes, every piece
  with the same sequence and bit 31 set. The sender sends one piece per call; the caller keeps calling while fragments
  remain. The message is complete when the send offset reaches the length **and** the last piece was shorter than
  1300 bytes; so a message whose length is a multiple of 1300 ends with an empty piece. Only then is the outgoing
  sequence incremented.
- Messages larger than 0x20000 bytes are a fatal error.

### Receiving (0x806be8a)

The client's receive path (MP 0x4481b0) is the same: sequence with bit 31 as the fragment flag, the 16-bit qport read
only on the server side, then a **32-bit** fragment start and a 16-bit fragment length.

- Read the sequence, strip bit 31 into a fragment flag; skip the qport on the server side (the server matches the
  sender by address and qport before calling this, see 0x80960e2); read the fragment header if present.
- Packets whose sequence is not greater than the last accepted one are dropped (out of order / duplicate).
  The gap `sequence - incoming - 1` is stored as the dropped count.
- Fragments: a new sequence restarts reassembly at length 0. A piece whose start differs from the bytes collected so
  far is dropped (a lost piece makes the whole message unrecoverable; the sender does not resend). A negative length,
  a length running past the packet, or a total above 0x20000 is illegal and dropped. A piece of exactly 1300 bytes
  means "more to come" and nothing is delivered yet. A shorter piece completes the message: it is rebuilt as
  `int32 sequence` (without the fragment bit) followed by the reassembled bytes and handed on, with the read
  position placed after that leading sequence. A reassembled message larger than the destination buffer is dropped.
- When a packet (or a completed message) is accepted, the incoming sequence becomes its sequence.

### Game payload framing above the netchan (for E2)

- Client to server (read in 0x80960e2): after the netchan header, `uint8 serverId`, `int32 messageAcknowledge`,
  `int32 reliableAcknowledge`, then the rest of the packet is scrambled (0x8097562) and Huffman-compressed (0x809114e).
  The decompressed stream is a sequence of 3-bit operation codes: 0 = user commands with delta, 1 = user commands
  without delta, 2 = a reliable client command (more operations follow), 3 = end.
- Server to client (0x809aba2, 0x8097626): the first 4 bytes of the message are sent as they are; the rest is Huffman
  compressed, then scrambled (0x80974d8) from byte 4 onward, then handed to the netchan.
- Scrambling (0x80974d8 server to client, 0x8097562 client to server; the client mirrors both): each byte i of the
  region is XORed with a running **8-bit** key. Before byte i the key is XORed with `c << (i & 1)` (low 8 bits kept),
  where `c` is the next character of a per-message string; at the string's terminating zero the string restarts
  (an empty string leaves the key unchanged). There is no character substitution. Scrambling is its own inverse.
  - Server to client: initial key = low byte of `challenge XOR sequence`, where sequence is the netchan outgoing
    sequence of this packet (the first field of the channel state, read before the transmit increments it). The
    string is the text of the last reliable command received from this client (server client structure +0x20844).
    The region starts after the leading 4 bytes.
  - Client to server: initial key = low byte of `challenge XOR serverId XOR messageAcknowledge` (client structure
    +0x20820, +0xae710, +0x20818). The string is the server's own reliable command number `reliableAcknowledge & 127`
    (128 slots of 1032 bytes at +0x40c). The region is everything after the 9 header bytes.
  - Observed: with these keys every gamestate and snapshot of the 1.3 server decodes, also after reliable commands
    were exchanged in both directions.
- The leading 4 bytes of a server message are the number of the last reliable client command the server received
  (observed: it follows the commands sent by the test client).

### Server to client operations (MP 0x4143e0)

The client decompresses the whole remaining message (MP 0x444050) and then reads **whole bytes** as operation codes:
0 = nop, 1 = gamestate, 4 = server command, 5 = download (`TODO(spec)`), 6 = snapshot, 7 = end of message. Any other
value is a fatal "illegible server message". Loose bits inside an operation use the mixed bit packing of section 2 on
the decompressed buffer.

- Server command (4): `int32 sequence`, string (section 2). Reliable: the client keeps the last 128 by
  `sequence & 127`; its `reliableAcknowledge` is the highest sequence received. The text is a console-style command
  (`v name "value"` sets a client cvar, observed).
- Gamestate (1, MP 0x413bd0): `int32 serverCommandSequence`, then byte-coded entries until 7:
  - 2: configstring: `int16 index` (0..2047, else fatal), big string. The texts are stored back to back in a buffer
    of 0x20000 bytes (overflow is fatal).
  - 3: baseline: entity number in 10 bits (0..1023), then the entity frame body of section 7 relative to an all-zero
    entity state. The baselines are made once per level (VAs in the 1.3 Linux dedicated server): the server's map
    start (0x80938f0) copies the entity state of every entity from 1 to the entity count whose byte +0xf0 is set
    (`TODO(spec)`: that byte; the linked flag fits) into a fixed array (0x8092c86 -> 0x844261c, 0x174 bytes per
    entity), and every gamestate of that level writes the entries of that
    array (0x808f4c4..0x808f533: each entry whose number is set, as op 3); the snapshots code an entity the delta
    frame lacks against the same array (the entity list below). A client that joins while the level runs thus gets the
    baselines every other client has. openiw2 builds them with the level's first gamestate and keeps them until the
    next map (`net::Server`, a new level through `newMap`); built anew for each gamestate, a later joiner's baselines
    replaced the ones the earlier clients decode against, and each entity new to their delta frame (a new body or
    dropped weapon, the live entities after a killcam, a snapshot without a delta) came out wrong for them: bodies and
    weapons gone, or of the wrong type.
  - 7: end, followed by `int32 clientNum` and `int32 checksumFeed` (the base of the user-command key, section 6).
- Snapshot (6, MP 0x4136c0): `int32 serverTime`; `uint8 deltaNum` (0 = not delta-coded, otherwise the frame
  `messageNum - deltaNum`, where messageNum is the netchan sequence of this message); `uint8 snapFlags` (bit 2: the snapshot is not used to set the client's first frame and clock, MP 0x402ec0; bit 4 flips
with every map restart; no other bit was found tested by the client paths read); the player
  state (section 7.3); the entity list (MP 0x412fb0); the client list (MP 0x413310 / server 0x809847f).
  - The client keeps 32 frames by `messageNum & 31`; a delta from a frame that is missing or overwritten is dropped
    ("Delta frame too old"), as is one whose entities or clients fell out of the 2048-entry parse rings.
  - Entity list: repeated `number` (10 bits) followed by the entity frame body (section 7) coded against the same
    number in the delta frame, or against the baseline when the delta frame does not have it; number 1023 ends the
    list. Numbers ascend; entities of the delta frame that are not named are carried over unchanged.
  - Client list: before each client frame a 1 bit, then the 6-bit client number and the frame body coded against the
    delta frame's client state (or zero); a 0 bit ends the list.

### Client to server operations (0x809114e)

After the 9 header bytes the rest is unscrambled and Huffman-decompressed; then 3-bit operation codes:
- 2 = reliable client command: `int32 sequence`, string (0x8090bac). The client resends every command after the
  last one the server acknowledged.
- 0 / 1 = user commands with / without a delta snapshot (0x8090e34): `uint8 count` (1..32), then the commands
  (section 6). With op 0 the snapshot the client acknowledged (`messageAcknowledge`) is the delta base for the next
  snapshot; with op 1 the server sends a full snapshot.
- 3 = end.
- `serverId` is the low byte of the `sv_serverid` value of the system-info configstring (index 1).
- How the server picks it (VAs in the 1.3 Linux dedicated server): the id is one byte the server keeps (0x8423008) and
  writes to the `sv_serverid` dvar (registered at 0x8093dc2) whenever it changes. A map load (0x8093813..0x8093848)
  adds 0x10 to the byte, keeping 8 bits, and adds 0x10 once more when the high nibble came out 0; the low nibble stays.
  A restart that keeps the loaded level (0x808bf20..0x808bf55, which also flips snapshot flag 4) raises only the low
  nibble, modulo 16, and keeps the high one: that is the "only the high nibble equal" case below. So two map loads in
  a row never share an id (the high nibble walks 1..15 and skips 0), and a client tells a new map from a gamestate sent
  again by the id alone. The byte lives in zero-initialised storage and no other writer was found, so the first map
  gets 0x10; `TODO(spec)`: a clear of the structure around it at a server shutdown was not looked for. openiw2
  (`net::nextMapServerId`, used by the dedicated server and iw2view's listen server) applies the map-load rule to every
  level it loads, a restart that reloads the level included (a restart in place keeps the id, below). Before,
  openiw2 took a time-based byte, which repeated the previous id about once in 256 loads; the clients then kept the
  old level under the new map's snapshots (seen in the network soak: an sd map turret that dm had deleted stayed
  hidden after a change from dm to sd on mp_toujane).
- The packet's `serverId` decides what is read (0x809114e):
  - equal to the server's (or the client is downloading): the operations above are read;
  - only the high nibble equal (a map restart in progress): nothing is read; a primed client enters the world with
    its last command (0x808f628);
  - otherwise (an older map, or no gamestate yet): nothing is read, client commands included (the client sends them
    again under the new id). Only when the client acknowledged a message newer than the last gamestate
    (`gamestateMessageNum < messageAcknowledge`) the gamestate is sent again ("dropped gamestate, resending"); a
    gamestate still in flight is never sent twice.
- Sending the gamestate (0x808f302) first flushes the pending fragments, sets the client primed (state 3), and stores
  the outgoing sequence as `gamestateMessageNum`. A primed client that sends user commands with the current id enters
  the world. Clients not yet active still get a message every frame (0x809adea: the pending server commands, and a
  snapshot for every state but the zombie one), which is how a lost gamestate is noticed.
- Timing and cadence (VAs in the 1.3 Linux dedicated server): see section 4a. Corrected from an earlier reading: only
  **active and zombie** clients get the pending server commands and a snapshot; primed and connected clients get a
  message with no operation but the end mark.
- Implemented: openiw2's server keeps the states free / connected / primed / active; connected and primed clients get
  a message without commands and without a snapshot; the map-restart
  nibble case is not modelled (a fast restart keeps the server id here, the clients stay on the gamestate they have). A client still on the old id is also treated
  as such when its stale id happens to equal the new one while it has not been sent the gamestate.

## 4a. Timeouts, send cadence, reliable-command limits (VAs in the 1.3 Linux dedicated server)

Registered at 0x8093c15..0x8093f8b (default, minimum, maximum): `sv_fps` 20, 10, 1000; `sv_timeout` 240, 0, 1800
(seconds); `sv_zombietime` 2, 0, 1800 (seconds); `sv_maxRate` 0, 0, 25000; `sv_floodProtect` true;
`sv_kickBanTime` 300 (float seconds).

**Timeouts** (0x809657e, once per server frame). For each slot a `lastPacketTime` in the future is first pulled back
to the current time; test clients are skipped. A zombie (state 1) whose last packet is older than
`sv_zombietime * 1000` ms becomes free. Any other used slot whose last packet is older than `sv_timeout * 1000` ms
counts the check; when the count of consecutive failing checks **exceeds 5** the client is dropped with `EXE_TIMEDOUT`
and freed at once, without passing through the zombie state; a passing check resets the count. So a client disappears
six server frames after the time limit.

A drop by other means leaves the client a zombie: the slot is not reusable for `sv_zombietime`, except by a reconnect of
the same address. A kick restarts the zombie timer from now (0x808c3a6). Zombies keep getting snapshots and commands in
the original; openiw2 does not send any more after the single drop message.

**Rate and snaps** (userinfo at 0x8090863..0x8090963, stored per client). `rate`: absent → 5000; else clamped to
1000..90000. A LAN address (0x80d5638: loopback, 10/8, 127/8, 169.254/16, 172.16/12, 192.168/16 and the addresses of
local interfaces) gets 99999 instead, unless the dvar at 0x84a8780 is 2 (`TODO(spec)`: taken to be `dedicated`, 2 = internet; the registration was not read). `snaps`: absent
→ 50 ms between snapshots; else clamped to 1..30 and the delay is `1000 / snaps` integer ms. A `sv_maxRate` other
than 0 (raised to 1000 if below) lowers the rate used. openiw2: a `snaps` above 30 asks for the snapshots between
the game frames (section 10 "Snapshot rate"; clamped to `sv_snaps` there).

**Cadence** after a client message (0x809aba2..0x809adb8): for a loopback or LAN address the next message is due at
once (time - 1), so it follows the next server frame whatever the rate. Otherwise the delay is
`(min(bytes,1500) * 1000 + 48000) / rate` ms (0x809aad0; `bytes` is the compressed size plus 4), raised to the client's
snapshot delay; a client that is not active and has no download pending waits at least 1000 ms. The due time is the
server's own time plus the delay (0x809ad66), and that time advances by whole frames (0x8096dc3): a delay of one
frame or less is due at the next frame. openiw2 counted the delay from the real time of the send, which lies a few ms
after the frame; the next frame then often came before the due time and the snapshot waited a frame more (a remote
client with snaps 20 got about one snapshot in ten 100 ms after the previous one; a LAN client has no delay). Now the
delay counts in server time as well (tests/test_net_gameclient.cpp, remote cadence: 59 snapshots in 3 s, none more
than a frame apart; before 53 with 6). `SV_SendClientMessages`
(0x809bcff) skips free slots and clients whose time has not come.

**Reliable server commands** (0x8094857, sender 0x8094a10): after incrementing the sequence, if exactly 129 commands are
unacknowledged, the server sends the out-of-band text `disconnect`, marks the client to be dropped with
`EXE_SERVERCOMMANDOVERFLOW` (0x808f2b8, taken at the next send, 0x809ac1e) and replaces the command by
`w "EXE_SERVERCOMMANDOVERFLOW"`. The commands are kept in 128 slots of 1024 bytes (index `sequence & 127`), filled
by a copy limited to 1024 bytes (0x80949a0..0x80949c7 calling 0x80688e4), so a command of 1024 characters or more is
cut to its first 1023 and the server prints `WARNING: Reliable command is too long (%i/%i) and will be truncated:
'%s'` (length, 1024, text); the copy also turns `%` into `.`. The message writer (section 2) therefore never meets
a string it would replace by an empty one. The longest command a full server makes is the scores list `b`
(docs/spec/mp-scoreboard.md): its client part stops at 1024 bytes and the header comes before it, so with 64 clients
and long numbers its last row can be cut. openiw2 stores the commands the same way (`Server::sendServerCommand`;
tests/test_net_server.cpp).

**Reliable client commands** (0x8090bf8): a sequence not newer than the last is ignored; a gap (more than last + 1)
drops the client with `EXE_LOSTRELIABLECOMMANDS` and stops the message. Flood protection (0x8090cf0): an active client
under `sv_floodProtect` whose command arrives before `nextReliableTime` has the command ignored (only logged) unless the
text starts with `team `, `score ` or `mr ` (those never count); commands that do count set `nextReliableTime` to now +
800 ms; the sequence advances in every case.

**Client message parser** (0x8091332): operation bytes other than 0 (move), 1 (move without delta) and 3 (end) print
`WARNING: bad command byte %i for client %i` and stop the message.

**Delta request** (0x8098628): a request older than 28 messages, or whose entities have left the snapshot ring, is ignored
(the frame is written without delta). openiw2 keeps full snapshots per frame so only the age test applies.

**Ping** (0x80963c8). Non-active client: 999. Otherwise the mean of `ack - sent` over those of the 32 frames with an ack
time > 0 (cleared to -1 when sent); no such frame → 999; above 999 → 999. The ack time of a frame is stored by every
user-command packet naming it (0x8091021), so a later packet that repeats the same acknowledgement raises it. The stamp
is the server's frame time (0x8091043 stores the value that the frame loop advances by the frame length at 0x8096dc3),
not a wall clock; openiw2 stamps the real receive time. A client sending more often than snapshots arrive keeps
acknowledging the last snapshot until the next one lands, so the ping reads about one snapshot interval above the round
trip (about 50 ms on loopback at sv_fps 20). TODO(spec): whether the frame-time stamp makes the original read lower
in practice.

**Source port** (0x8094bf4, 0x80961eb): a packet whose IP and qport match a client but whose source port differs moves
that client to the new port (and replies go there).

## 5. Connectionless (out-of-band) packets

An out-of-band packet starts with the 4 bytes `FF FF FF FF` followed by text. The sender (0x806c8cc) sends the 4 bytes
and the text **without** a terminating zero. Texts longer than 0x1fffc bytes are refused.

The server dispatcher (0x809594e) checks the prefix, skips packets whose text starts with `pb_` (PunkBuster; openiw2
ignores them), reads one line with the line reader (§2), splits it into tokens and dispatches on the first token.

Tokenizer (0x8060346): up to 512 tokens; whitespace is any byte ≤ space; `//` comments end the line and `/* */`
comments are skipped; a token in double quotes may contain spaces and ends at the closing quote (0x8060455: the sequence `\"` inside a quoted token
keeps the quote in the token and drops the backslash; it does not end the token); an unquoted token ends at whitespace or a quote.

Info strings are `\key\value\key\value…` (lookup 0x80b8108, set 0x80b85ce).

| Request (first token) | Handler | Reply |
|---|---|---|
| `getstatus [challenge]` | 0x8094c84 | `statusResponse\n` + server info string + `\n` + one line per connected player `score ping "name"\n` |
| `getinfo [challenge]` | 0x809537c | `infoResponse\n` + info string |
| `getchallenge <?> [guid]` | 0x808d18e | `challengeResponse <n>` |
| `connect "<userinfo>"` | 0x808e2aa | `connectResponse`, or `error\n…` |
| `ipAuthorize …` | 0x808da2a | (authorize server reply; not used by openiw2) |
| `rcon …` | 0x8097188 | `TODO(spec)` (E2+) |
| `v …` | 0x8094b56 | `TODO(spec)` |
| `disconnect` | — | ignored |

### getstatus

The server info string is the set of server-info cvars with `challenge` set to the request's second token, plus
`pswrd` (`1` if `g_password` is set, else `0`) and `mod` (`1` for a mod / non-main data, else `0`). The player lines use
the format `%i %i "%s"\n` (score, ping, name) and are appended while the total stays below 0x20000 bytes.

### getinfo

Keys, in this order, each only under the stated condition:
`challenge` (second token of the request), `protocol` (118), `hostname`, `mapname`, `clients` (connected players,
if non-zero), `sv_maxclients` (public slots available, if positive), `gametype`, `pure` = 1 (if the server is pure),
`minPing`, `maxPing` (if non-zero), `game` (fs_game, if set), `sv_allowAnonymous`, `con_disabled` (if set),
`pswrd` = 1 (if a password is set), `ff` (scr_friendlyfire, if non-zero), `kc` (scr_killcam, if non-zero), `hw` = 1
(always), `mod`, `voice`, `pb`. Values are decimal integers or strings. openiw2 reports `pb` 0.

### getchallenge

- The server keeps a table of 1024 challenges `{address, challenge, time, …}`. An unknown address takes a free
  slot, or the oldest one; its challenge is `rand() ^ (rand() << 16) ^ serverTime`.
- Original: if the request comes from a LAN address while LAN authorisation is off (the default), the server
  answers `challengeResponse %i` at once; otherwise it first asks the authorize server (`getIpAuthorize`) and answers when
  that reply arrives or times out. A third token (GUID / key hash, up to 32 characters) is stored with the challenge when the request has
  exactly three tokens. The 1.3 client always writes the second token as a literal `0` (format at 0x40e3e0 of the patch
1.3 MP executable). `TODO(spec)`: whether the server reads this token (its handler at 0x8095c52 was not read).
- openiw2: always answers immediately (the LAN path). No authorize traffic.

### connect

The single argument is the client's userinfo. The handler checks, in order: `protocol` must equal 118, else the reply
is `error\nEXE_SERVER_IS_DIFFERENT_VER` followed by byte 0x15 and `1.3\n` (the 0x15 separates a localisation key from
its argument); `challenge` must match the stored challenge for the address (`error\nEXE_BAD_CHALLENGE`); ping limits
(`EXE_ERR_HIGH_PING_ONLY`, `EXE_ERR_LOW_PING_ONLY`); reconnect throttling; password; free slot
(`error\nEXE_SERVERISFULL`). The password step (0x808eb0d) reads the userinfo key `password` and compares it with
`sv_privatePassword`: equal, the free-slot search starts at slot 0, else at `sv_privateClients`; it runs up to
`sv_maxclients`, and the first free slot (state 0) is taken, none gives `error\nEXE_SERVERISFULL` and the console line
"Rejected a connection." (openiw2: `Server`, tests `svconsole`). A wrong password is not an error by itself; the game's own
`g_password` check rejects with GAME_INVALIDPASSWORD later. The `qport` key is taken from the userinfo. On success the server creates the netchan for
the client and replies `connectResponse`. Details of slot allocation and the game's own rejection are E2 work.

### Version gate (OpenIW2 extension)

Not in the 1.3 protocol: an OpenIW2 server admits only clients of the same OpenIW2 release, because the protocol of
OpenIW2 itself changes between releases (snapshot rate, prediction, extension commands) while the 1.3 protocol number
stays 118.

- **Release.** The build's version is `git describe --tags --always --dirty` of the checkout (CMakeLists.txt,
  `buildVersion()` in src/util/log.h; the main menu corner and "Check for updates" use the same). The gate uses only
  `MAJOR.MINOR.PATCH`, read by the parser the update check also uses (src/util/version.h): an optional leading `v`,
  three decimal numbers, then nothing or a `-` / `+` suffix, which is dropped (`v0.4.4-3-g1a2b3c4-dirty` is 0.4.4, so
  a build between tags counts as its last tag). Anything else (a bare commit hash, an empty string) is an unknown
  release.
- **Client.** The connect userinfo carries the key `openiw2` with the client's release (`GameClient` and the protocol
  test client). A build with an unknown release leaves the key out. TODO(spec): whether a 1.3 server accepts the extra
  userinfo key was not checked.
- **Server.** Right after the protocol and challenge checks above, and before the slot search (a refused request must
  not free the slot of a client with the same address and qport), the server compares the key with its own release. A
  different or missing release is refused with `error\n` and a plain-text reason, no localization key (a client of an
  older release has no string for it and shows plain text as it is, section 14):
  - `Server runs OpenIW2 <server>, you have <client>. Download the matching version.`
  - `Server runs OpenIW2 <server>, you have an unknown version. Download the matching version.` (key missing or unparseable)

  The console prints `Version gate: refused a connection: <reason>`. The client ends the handshake on any `error`
  reply (section 10, connection states): it shows the reason in the error dialog and sends no further `getchallenge` or
  `connect`.
- **Off.** The cvar `sv_allowAnyVersion` (default 0; dedicated server and listen server) admits every release, for
  development with mixed builds. A server whose own release is unknown cannot name the release to compare, so its gate
  is off (the dedicated server prints `Version gate off: this build has no release version.`).
- **Bots and the host.** Bots are added by the game and the listen server's host plays in the server's own world;
  neither sends `connect`, so the gate never sees them.
- **Server info.** `getinfo` and `getstatus` end their info string with `openiw2` = the server's release (left out when
  unknown).
- **Consequence.** Clients that send no `openiw2` key, which includes the original 1.3 client, are refused unless
  `sv_allowAnyVersion` is 1.

Tests: `net_server` (same release admitted; other and missing refused with the text, no slot, no resend;
`sv_allowAnyVersion`; both replies carry the key), `net_gameclient` (the error dialog shows the text verbatim),
`dedicatedstart` (a dedicated server with a bot: the key in both replies, another release refused, admitted after `set
sv_allowAnyVersion 1`).

## 6. Delta-coded user commands

A user command is 28 bytes: `int32 serverTime`, `int32 buttons`, `uint8 weapon`, `uint8 offhand`, two padding bytes,
`int32 angles[3]` (only the low 16 bits are sent), `int8 forwardmove`, `int8 rightmove`, two padding bytes.
`TODO(spec)`: names of the two byte fields are inferred.

Writer 0x8068bc0, reader 0x8068f9e. Every delta is relative to the previous command and protected by a 32-bit key:

- **serverTime** (not keyed): if `to - from` is below 256 (unsigned), a 1 bit and one byte with the difference,
  otherwise a 0 bit and the full 32-bit value.
- **Movement** is sent as a 4-bit class: forward ≥ 11 → 1, ≤ -11 → 2; right ≥ 11 → 4, ≤ -11 → 8 (0x8068b20). The
  receiver turns the class back into ±127 / 0 (0x8068b66). Small movement values are therefore lost.
- Keyed fields: a value of N bits is written as `value XOR key` (N bits). A keyed "delta" field writes a 0 bit when
  the value equals the base, otherwise a 1 bit and the keyed value (0x806871c for N bits, 0x806886e for 16 bits
  written as a whole short). The reader masks the key to N bits (mask table 0x817d880 holds `(1 << n) - 1`).
- Layout after serverTime:
  1. Keyed bit "changed". If 0, the command equals the base apart from serverTime.
  2. Keyed bit "major". It is 1 when the upper buttons (bits 1..18), weapon, offhand or the third angle changed.
  3. Minor case: the key is XORed with the new serverTime, then: keyed bit = buttons bit 0, delta16 angle 0,
     delta16 angle 1, keyed delta 4-bit movement class.
  4. Major case: keyed bit = buttons bit 0, delta16 angle 0, delta16 angle 1, keyed delta 4-bit movement class, all
     still with the **old** key; then the key is XORed with serverTime and the rest follows: delta16 angle 2, keyed
     delta 18 bits = buttons >> 1, keyed delta 7 bits weapon, keyed delta 7 bits offhand.
- Key (0x8090e34): `checksumFeed XOR messageAcknowledge XOR hash(serverCommand[reliableAcknowledge & 127])`, where
  checksumFeed comes from the gamestate and the hash (0x80acaa4) runs over at most 32 characters of the server's
  command text: `h = sum(signed char c[i] * (i + 119))`, then `h ^ (h >> 10) ^ (h >> 20)` (arithmetic shifts).
  Observed: forward movement sent with this key moves the player on the 1.3 server.
- The first command of a packet is coded against a base command rebuilt from the player's current state
  (0x80689a6): all zero, then weapon = player-state byte +212, offhand = byte +208; for angles 0 and 1:
  `(trunc(viewangles[i] * 65536 / 360) & 0xffff) - delta_angles[i]`, kept to 16 bits (angle 2 stays 0); buttons:
  0x100 or 0x200 when pm_flags (+12) has 0x800000 and eFlags (+160) has 8 or, failing that, 4; 0x80 when leanf (+76)
  is positive, 0x40 when negative; 0x1000 when fWeaponPosFrac (+220) is non-zero. Each further command of the packet is
  coded against the previous one.

## 7. Delta-coded entity, client and player state

### Field table

Each structure is described by a table of `{name, byte offset, bits}` entries (12 bytes each). Bit codes:

- `0`: float. Equal → 0 bit. Otherwise 1 bit, then: value 0.0 → 0 bit; an integral value in [-4096, 4095] → 1 bit,
  0 bit, then `value + 4096` as 5 bits followed by one byte with the remaining high bits; anything else → 1 bit, 1 bit,
  raw 32 bits as a long (0x80692dc).
- `-99`: float with a smaller shortcut: integral values in [-512, 511] are sent as `value + 512` in 2 bits plus one
  byte.
- `-100`: angle: 0.0 → 0 bit, else 1 bit and a 16-bit angle as a short.
- `N` (other): integer of |N| bits. 0 → 0 bit; else 1 bit, the low `|N| mod 8` bits as loose bits, then the remaining
  bits as whole bytes, least significant first.

All fields begin with the changed/unchanged bit described above. A negative code -N (N below 32) is a signed integer:
after the |N| bits are read, bit N-1 is extended into the higher bits (MP 0x445700 for the structure reader, MP
0x446ca0 for the player state). openiw2's tables have no signed 32-bit field (the original's extension would turn such a
value with its top bit set into -1).

### Structure frame (0x80696bc)

- `number` (entity or client number) is written with a fixed bit count; client state frames have an extra leading
  1 bit.
- Removed (`to` absent): number, then a 1 bit.
- Otherwise the writer finds the last changed field (count `lc`, 1-based). If none changed and the caller does not
  force output, nothing is written. If none changed but output is forced: number, 0 bit (not removed), 0 bit (no
  changes). If something changed: number, 0 bit, 1 bit, one byte `lc`, then the first `lc` fields in table order.
- Reading (MP 0x445a40, shared by the entity, archived-entity and client tables, each with its field count): a 1 bit
  is a removal. A 0 bit then 0 bit is "unchanged" (the result is the base). Otherwise `lc` is read; **a count above the
  table's field count marks the message overflowed and returns without reading a field** (the snapshot reader checks
  the overflow flag after the entity and client lists, 0x4138b7, and drops the whole snapshot). openiw2 does the same
  (`readDeltaStructBody` marks the message; the clients drop the snapshot or gamestate). The fields after `lc` are
  the base's.

Tables (VAs): entity state 59 fields at 0x81417a0, number in 10 bits (0x806984c); archived entity (shared entity
data, begins with `absmin`) 68 fields at 0x8141ae0, number in 10 bits (0x806989a); client state 22 fields at
0x8141f60, number in 6 bits, extra leading bit (0x80698e8). A plain list variant without the frame writes one "any
changed" bit and then every field (0x8069602).

The client holds the same tables (entity MP 0x59bda0, archived entity MP 0x59c068, client MP 0x59c398, player
state MP 0x59c4a0, objective MP 0x59c990): same field order, offsets and bit codes as the server's. Structure sizes:
entity state 240 bytes, archived entity 276, client state 92, player state 9896, objective 28, HUD element 128.
`src/net/netfields.cpp` lists them; see "Field tables in openiw2" below.

### Field tables in openiw2

Each table is an interoperability constant: the protocol fixes the order of the fields (it decides which fields the
`lc` count covers), the bit code of each field, and therefore the byte layout of the structure the coder reads.
openiw2 records exactly those three things, with offsets into its own structure layouts of the sizes given above,
which keep the original field order and offsets so that a delta base received from a 1.3 peer can be used as is.
The names in the tables are only labels: a field that has a counterpart in the GPL Quake III Arena tables
(code/qcommon/msg.c, `entityStateFields` / `playerStateFields`) carries the Quake III name; every other field has a
name chosen by openiw2 that describes its meaning as far as it is known. Meanings below that are not backed by an
address are `TODO(spec)`; the wire behaviour does not depend on them.

- Entity state (59 fields, server 0x81417a0, client MP 0x59bda0): the two trajectories (`pos` for position, `apos`
  for angles; type, start time, duration, base, delta, laid out as in Quake III), entity type and flags, the event
  ring (sequence number, four events, four parameters, plus a single event parameter), animation numbers for legs
  and torso, the weapon, owner / ground / other / attacker entity numbers, a type-dependent index, the solid
  (bounding box) code, a loop sound, a constant light, two free times, a second origin and angle set, and openiw2's
  `leanFraction`, `surfaceType`, `scale`, `damageFlags`, `moveAnimClass`, torso height offset and torso / waist pitch
  angles, and the head icon and its team (head-icon fields: `TODO(spec)` exact use).
- Archived entity (68 fields, server 0x8141ae0, client MP 0x59c068): an entity state as above followed by the
  world bounds (`boundsMin`, `boundsMax`), the server-side flags word and a two-word client visibility mask. Field
  order differs from the entity table; offsets of the shared part are the same.
- Client state (22 fields, server 0x8141f60, client MP 0x59c398): team, body model, the player name as eight 32-bit
  words (`nameBytes[0]` … `nameBytes[28]`, the index is the byte offset within the name), and six attached models
  with their tag numbers.
- Player state (105 fields, server 0x8142520, client MP 0x59c4a0): the Quake III movement core (command time,
  pm type / flags / time, origin, velocity, view angles, delta angles, gravity, speed, ground entity, event ring,
  animations and timers, damage event / yaw / pitch / count, client number, weapon and weapon state), and the
  1.3 additions under openiw2 names: view-height current / target / blend values, weapon timing and position
  fraction, owned-weapon and weapon-slot bit words, rechamber bits, aim spread, breath hold, offhand weapon,
  hint type and hint string, view lock entity and mode, view clamp centre and range, bounding box, ladder normal,
  prone yaw / pitch and torso pitch, mantle yaw / timer / transition / flags, jump start time and height, lean,
  grenade fuse, shell-shock type / start / duration, aim-down-sight delay, compass friend bits and a frame delta
  time. Offsets beyond the Quake III core follow the 9896-byte layout. `TODO(spec)`: the exact semantics of the
  bit words and the hint fields.
- Objective (6 fields, server 0x8142a20, client MP 0x59c990): origin, owning entity number, team and icon material.
- HUD element (32 fields, server 0x8142b80): position (`x`, `y`, `z`), element type, colour and the colour faded
  from, screen and origin alignment, font and font size, material, size, value, text and label indices, sort,
  foreground flag, the fade / scale / move animations (start time, length and the values they start from), and a
  time and duration.

### 7.3 Player state (writer 0x806a1c0..0x806aac0, reader MP 0x446ca0)

Fields (table of 105 at 0x8142520): `uint8 lc` (fields up to the last changed one), then for each of the first `lc`
fields a changed bit and, when changed, the value. Unlike the entity coder there is **no zero shortcut** for integers
and floats:
- float (0): 0 bit, then `value + 4096` as 5 loose bits and one byte (integral values in [-4096, 4095]);
  otherwise 1 bit and the raw 32 bits as a long. The reader rebuilds `low5 + (byte - 128) * 32`.
- angle (-100): 0 bit when the raw value is 0, else 1 bit and a 16-bit angle as a short.
- integer: the low `|N| mod 8` bits as loose bits, then whole bytes. A negative bit code marks a signed field: the
  reader sign-extends from bit `|N| - 1`.
Fields after `lc` are copied from the delta base. The original checks nothing against the table here: its loop runs
`lc` times over the 105-entry table (MP 0x446ca0) and would read past its end for a larger count, so the behaviour for
`lc` above 105 is undefined there. openiw2 treats it as invalid data: the message is marked overflowed (the snapshot is
dropped) and no field is applied. Then the extra sections, each guarded by one bit:
1. stats (+300, 6 int32): bit, 6-bit change mask; stats 0, 1, 2 and 4 as shorts, stat 3 in 6 bits, stat 5 as a byte.
2. ammo (+324, 64 int32): bit, then four groups of 16: per group a bit, a short mask, one short per masked slot.
3. ammo in clip (+836, 64 int32): the four groups as above **without** a leading section bit: they are always
   present, also when the ammo section's bit is 0 (confirmed by the spec-only decoder of section 9 on the 1.3
   server's stream).
4. objectives (+1508, 16 × 28 bytes): bit, then per objective its state (int32 at +0) in 3 bits and the plain field
   list of section 7 (6 fields, table 0x8142a20) without force.
5. HUD elements: bit, then two arrays of 31 elements of 128 bytes, the one at +5928 first, then the one at +1960
   (0x8069f84): count of leading elements whose type (int32 at +0) is non-zero in 5 bits; per element the index of the
   last changed field in 5 bits and the fields up to and including it with the entity field coder (table of 32 at
   0x8142b80). The reader (MP 0x445db0) zero-fills every element from the count to the end of the array (31 elements,
   128 bytes each) and keeps the base's values for the fields after `last` of a listed element.

## 8. Implementation notes (openiw2)

`src/net` implements §2–§5 as a library without game integration: the message buffer, the Huffman coder (tree
built at start-up from the frequency table), the netchan with fragmentation, connectionless parsing and replies
(getinfo / getstatus / getchallenge / connect checks of protocol and challenge), the usercmd delta coder, the field
encoder of §7 for caller-supplied tables, and a UDP socket for macOS and Linux.

`src/net/scramble.cpp`, `src/net/playerstate.cpp`, `src/net/netfields.cpp` and `src/net/client.cpp` (a test
client: connect, gamestate, reliable commands, user commands, snapshot decoding) implement sections 4–7.

`src/net/server.cpp` is the dedicated-server core: the connectionless handshake of section 5 (a slot is taken on
`connect`, a reconnect from the same address and qport reuses it, `error\nEXE_SERVERISFULL` when none is free), one
netchan per client, the gamestate (resent while the client has not acknowledged it), reliable commands in both
directions, user commands (a connected client that acknowledged the gamestate and sends commands enters the world),
snapshots every 50 ms delta-coded against the frame the client acknowledged (32 frames kept), a `disconnect` client
command and a silence timeout. The game sits behind an interface (configstrings, baselines, connect / begin / command /
think / disconnect, one snapshot view per client). `tools/iw2server` runs the multiplayer World behind it: user
commands drive `playerMove` (src/game/pmove.cpp) and the player entity's origin, the snapshot carries origin, velocity,
view angles and the other players. Section 11 lists what follows the 1.3 layout and what is still open
(rate, snaps and the drop and timeout rules: section 4a).

`src/net/gameclient.cpp` is the game client of section 10 (non-blocking connection states, configstring updates,
server and client commands, a history of 64 user commands, the snapshot pair for interpolation) and
`src/netgame/netmove.cpp` the movement both sides share: `tools/iw2server` runs every user command with it and the
client predicts with it, so the prediction matches the server exactly when the start state does. `iw2view +connect`
shows the map without its gametype (src/game/mpremote.cpp): the local player predicted, the others as third-person
puppets. Section 11 describes what the snapshots carry; section 12 the LAN browser.

`tools/iw2netinfo` answers getinfo / getstatus / getchallenge on a UDP port (`serve [port] [seconds]`) or sends a
query to a server (`query host[:port] getinfo|getstatus`).

## 9. Interoperability check

`tools/iw2netclient host[:port] [seconds] [-v] [-f] [-c command]` connects to a server without authorisation (the
server must accept LAN connections without a key and run with `sv_pure 0`), prints the configstrings, decodes every
snapshot and reports the player's origin; `-f` sends forward movement, `-c` a reliable command. The test
`net_interop` runs it when `IW2_TEST_LNXDED=host:port` names a running 1.3 dedicated server (see
docs/debug-flags.md). Observed with the 1.3 Linux dedicated server on mp_toujane (dm): 282 configstrings, 38 baselines,
continuous delta snapshots with 27 entities, server commands in sequence, a spectator moving with `-f`, and a chat
command echoed by the server log.

**Bots on the 1.3 server.** `addtestclient` is a script function of the 1.3 dedicated server (function table entry
0x81875bc, handler 0x8116bd8), not a console command, so the rcon command does nothing there; a reference run with
bots uses a private copy of the gametype script that calls it and answers the team and weapon menus for the new
client. iw2server's console command `addtestclient` and `--bots` are openiw2 extensions. With bots the differential
test starts iw2server with as many bots as the reference has other clients and checks that each has a client state
and a player entity numbered by its client number.

**Spec-only decoder.** `tests/specdecoder.cpp` reads the server-to-client stream with code written only from
sections 2–7 (its own bit reader, Huffman tree, unscrambling, netchan, gamestate, snapshot and delta readers; it
shares only the byte counts and field tables). `tests/test_net_specdecoder.cpp` (ctest `net_specdecoder`) lets it
read, packet by packet, the stream the test client receives from iw2server (with a bot) and, with
`IW2_TEST_LNXDED`, from the 1.3 server, and requires every configstring, baseline and snapshot to be equal to the
test client's decode.

**Differential test.** `iw2netclient -s --dump file` runs a fixed scenario (after the first snapshot: `mr <serverId> 1
allies`, `mr <serverId> 2 sten_mp`, forward movement, two presses of attack, `score`) and writes every decoded item as
text. `tests/test_net_wirediff.cpp` (ctest `net_wirediff`, with `IW2_TEST_LNXDED`) runs it against the 1.3 server and
against `iw2server` on the same map and gametype and compares: the server- and system-info keys, every configstring
outside the ranges listed as open in section 11 (index and text), the number, type, model, weapon and position of
every baseline openiw2 sends, `snapFlags`, the player state's weapon fields (current, offhand, owned bits) and the
fields the 1.3 server always fills, the kind of the client state's body and attached models, and every `v` command.
Status on mp_toujane (dm, tdm, sd in the first round, ctf, hq): every configstring and every baseline equal, no
field difference in the compared set. With `IW2_TEST_ROUNDS` set and an sd reference whose bots leave each round (players
on both teams), the test instead watches both servers for 80 s and requires a round restart on each (configstring
13 with the restart time and both snapshot flag values); The round-start voice aliases (sayObjective, two seconds after the round
starts) are registered by both servers; a client connecting later finds them in the gamestate.

## 10. Game client (connection, server commands, prediction)

Sources: VAs in the patch 1.3 MP executable (`MP 0x4…`) and the 1.3 Linux dedicated server (`0x80…`).

### Connection states

The client walks through these states; the connect screen shows `EXE_AWAITINGCHALLENGE` and
`EXE_AWAITINGCONNECTION` for the first two (MP 0x53937e):
1. challenging: `getchallenge` is sent until `challengeResponse` arrives.
2. connecting: `connect "<userinfo>"` is sent until `connectResponse` arrives; the netchan is created then.
3. primed: the gamestate (op 1) arrived; the client sends user commands without a delta snapshot and waits for its
   first snapshot.
4. active: a snapshot arrived; from now on the view follows the snapshots.
The client repeats the current handshake packet when 3000 ms have passed since the last one (0x40e5a3 in the patch 1.3 MP
executable). `cl_connectTimeout` and `cl_timeout` both default to 200 s (0x410a82, 0x410a62); openiw2 keeps its shorter
own connect bound because its connect screen blocks. `TODO(spec)`: the numeric values of the states.

### Server commands

A gamestate is preceded by the reliable commands still pending for the client (as in Quake III's
SV_SendClientGameState): the next user commands are keyed with the text of the last acknowledged command (section 6),
so the client must have that text. `TODO(spec)`: confirm the order in the 1.3 server.

The cgame splits the command text into tokens and dispatches on the **first character** of the first token
(MP 0x4d1b80; anything else prints "Unknown client game command"). The server builds the texts with `%c` and the
letter (e.g. the configstring update below), so the letter is the whole command name:
- `d <index> <text>`: configstring `index` changed (the dedicated server sends it at 0x8092961 with format
  `%c %i %s`, letter 0x64). The text is the rest of the command after the index. Strings longer than the chunk size (0x400 bytes,
  0x8092866) are sent as several commands with the same format: `x` for the first piece, `y` for middle pieces, `z` for the last;
  the client appends `x`/`y` pieces and applies the whole string at `z`. The cgame then reacts per index
  (MP 0x4d0c10): 0 server info, 1..: as listed in the gamestate.
- `t <index> [1]`: open the script menu of precache slot `index` (the dedicated server's `openmenu` method
  0x80fbc94 sends letter 0x74). The menu names are configstrings starting at 1246 (observed: `ingame`,
  `team_britishgerman`, `weapon_british`, `weapon_german`, `serverinfo_dm`, … at 1246..1255 on mp_toujane).
- `v <name> <value>`: set a client cvar (MP 0x4d1af0; docs/spec/mp.md "Server to client").
- `e` / `f`: one print routine (MP 0x4bf650); `c` / `g`: another (MP 0x4bf770). `h` chat, `i` team chat (both prefix
  the sender name, MP 0x4d1550). `TODO(spec)`: which of the print letters is the console line, the HUD line
  (iprintln) and the bold centre line (iprintlnbold), and the close-menu letter (candidates `u`, MP 0x4d12e0).
- `b`: the scores (dedicated server 0x80fdf08, client parse MP 0x4d02b0), the answer to the client command `score`;
  format and order in docs/spec/mp-scoreboard.md.

### Client commands

Reliable client commands (op 2) are console-style texts. The script menus send `mr <serverId> <menu index>
<response>` (docs/spec/ui.md); chat is `say <text>` / `say_team <text>`; voting is `callvote <type> [<argument>
[<argument>]]` and `vote <yes|no>` (docs/spec/mp-vote.md). `TODO(spec)`: the exact chat command names
on the wire.

### Client time

VAs in the patch 1.3 MP executable. The client keeps a server-time estimate for drawing and for its user commands:
- Per client frame (0x403080): `clientTime = realtime + timeDelta`, never below the value of the previous frame.
  When it reaches `newest snapshot serverTime - 5` the client marks the frame as extrapolating.
- First snapshot (0x402ec0): `timeDelta = snapshot.serverTime - realtime`, the floor is the snapshot time.
- Every later snapshot (0x402d70, once per received snapshot; the previous snapshot's serverTime is kept by the
  parser 0x4136c0 before the new one replaces it): the target is
  `snapshot.serverTime - realtime - (snapshot.serverTime - previous.serverTime) - 5`, i.e. one snapshot interval
  plus 5 ms behind the newest snapshot, so that the drawn time stays between the two newest snapshots. With
  `diff = target - timeDelta`: a positive diff (the client behind the target) first has the interval subtracted,
  unless the interval is over 500 ms; a diff below that is handled by the slow rule. Then `|diff| > 500` resets
  (`timeDelta = target`, the clock floor and the frame time become the snapshot time), `|diff| > 100` averages
  (`timeDelta = (timeDelta + target) / 2`), otherwise the slow rule: an extrapolating frame since the last snapshot
  takes 2 ms off the delta (and clears the mark), else the delta moves 1 ms towards the target.
  openiw2: an interval over 500 ms (or negative) counts as 50 ms in the target, so a long stretch without a valid
  snapshot resets the clock to the new snapshot instead of putting it back by the whole stretch (`TODO(spec)`: whether
  the 1.3 parser's previous serverTime also advances on snapshots it drops). The slow rule runs
  only while a time-scale value the client keeps equals 1 (`TODO(spec)`: which dvar).
- The cgame (0x4dfda0) draws at that time between the newest snapshot at or before it and the next one, by the
  fraction of the interval (0x4cca00; 0 when both have the same time); when the time lies before the current pair it is
  raised to the current snapshot. Without a newer snapshot the next snapshot stays the current one (the loop at 0x4dfe20
  asks for another only while both are the same and returns when there is none), so the fraction is 0.
  openiw2: the fraction is taken with the part of the frame's real time below the millisecond added to the (whole
  millisecond) client time. The 1.3 client's times are whole milliseconds; at 120 drawn frames a second the client
  time then moves by 8 or 9 ms per 8.33 ms frame, and everything drawn between two snapshots moves 4 % slower or 8 %
  faster from frame to frame (measured: the drawn speed of a walking player was off by 4.6 % in the median frame, 0.3
to 0.9 % with the fraction). The even clock below adds its own part below the millisecond. The
  commands keep the whole milliseconds (the wire format).
- Entity placement (0x4cda50, per entity and frame): a position trajectory of type 1, or of type 3 on an entity
  numbered below 64 (a player), goes through the pair routine 0x4cd8d0: the current state's trajectory is evaluated
  (0x513df0) at the current snapshot's time, the next state's at the next snapshot's time, and origin and angles
  (0x429b00) are taken between the two by the fraction. Every other trajectory is evaluated at the drawn time. So a
  player past the newest snapshot is held where that snapshot puts him: the pair is one snapshot and nothing is
  extrapolated at the drawn time. openiw2 moves him on for up to 30 ms first ("Past the newest snapshot" below).
- A reset can move the clock back: when the server's time falls behind (a long frame, frames without time) the
  client's clock runs on and the next snapshot resets it back to that snapshot. The commands follow the clock (the
  last command time is lowered to the new floor), so they are older than the last command the server ran.
- Server (0x8091091..0x8091147 in the 1.3 Linux dedicated server, the loop over a packet's commands): a command
  newer than the packet's last one is skipped (sent before a reset), and so is one not newer than the last command
  run; the game then clamps the command's time to the level time - 1000 .. + 200 (0x80f5d2e; "Command steps" below
  has the step). openiw2 adds one exception: after a jump of the server's
  own time (it fell over 500 ms behind its frame schedule, or its time fell over 500 ms behind the real time) each
  client may, for 3 s and once, run a command more than 400 ms older than the last one run, which then becomes the last
  command time. It runs nothing itself; the commands after it move normally. The player does not stand still
  until the clock has caught up, and without a jump old commands sent again never run.
- Commands never decrease: a command below the previous one carries the previous one's time (two commands in the
  same client millisecond or while the clock is held at its floor carry the same time; the server runs the first).
  openiw2 raised such a command to the previous + 1 ms before, so while the clock was held (an average step
  towards a lower target) the commands ran ahead of it and the server ran the player in slow motion.
- User commands carry that same clientTime as `serverTime` (never decreasing; equal times are possible), so the server's antilag rewind
  (docs/spec/mp-hud.md "Antilag") puts the other players where this client saw them when it fired. openiw2 draws
  what comes from the snapshots at the drawn time ("Drawn time" below), which is this time except for a moment after
  the snapshots stopped coming; the commands keep the clock's time.

### Client time: the even clock

openiw2 (src/net/clientclock.h; no 1.3 counterpart). The 1.3 rule above has three properties that show on the screen:
- The delta is a whole number of milliseconds and moves by 1 or 2 ms per snapshot. One such step is an eighth or a
  quarter of a frame at 120 frames a second, so everything drawn between two snapshots is that much faster or slower
  in that frame; with more snapshots a second ("Snapshot rate" below) the steps come more often.
- It assumes snapshots that arrive evenly. Measured on a LAN game whose server host was on Wi-Fi: the client got no
  snapshot for 160 to 320 ms and then 4 to 6 at once, 183 times in 96 s (about every 520 ms), and its commands reached
  the server the same way. A ping from the server host to its gateway showed the same rhythm (2 to 4 ms, rising to 70
  to 200 ms every half second, no loss); what holds the packets back on that path was not established. With the plain
  rule the first snapshot of a burst is late by more than 100 ms, so the delta goes half way back and the clock stands
  until real time has caught up (no command runs: the own player stands still, on the client and on the server); a few
  bursts later the delta is more than 100 ms behind and goes half way forward (the player leaps); in between the clock
  runs past the newest snapshot, where the other players are held. In that trace the command time stood in 137 frames
  of 7536 and leapt 32 times.
- It takes the time a snapshot was read as its arrival. A client reads the socket once per frame, so a snapshot looks
  up to one frame late (8 ms at 120 frames a second, 33 ms at 30), and a long frame makes every waiting snapshot look
  late by its whole length.

The even clock keeps the 1.3 rule's reset and replaces the rest (`ClientClock`, window 1500 ms):
- Arrival times. The socket asks the system for the time each datagram arrived (`SO_TIMESTAMP`; `UdpSocket::receive`
  returns its age), and the clock is given `read time - age` for a snapshot, never earlier than the read before it. The
  read time is the time the caller passes to the poll, so it must be taken right before it (iw2view does): a time taken
  before other work of the frame dates the waiting snapshots too early by that work's length, and the clock then runs
  that much ahead of the snapshots for its window (seen in a test that polled three clients with one time taken before
  the frames of the others: 150 to 320 ms ahead). Without such a time (the in-memory network of the tests) the read
  time is used, and snapshots read after a gap of more than 100 ms between two reads (a long frame of the client) are
  left out, as they say nothing about the path.
- Target. Per snapshot the clock notes `offset = snapshot time - arrival time` and the interval to the snapshot before
  it. Over the snapshots of the last 1500 ms of real time: `best` is the largest offset (the least delayed snapshot),
  `interval` the second largest of the last five known intervals (one lost snapshot does not change it; another
  snapshot rate, or a server that leaves out every other snapshot of a remote client, is followed within two
  snapshots, by the longer interval; a change of the interval by 10 ms or more that the last three intervals all show
  puts the delta on the new target at once, so the start of a killcam, with its one snapshot per game frame, does not
  leave the clock past the newest snapshot while it slews; lost snapshots lengthen single intervals and are slewed), and `cover` the delay (`best - offset`) that 90 % of the snapshots with a delay
  of at most 40 ms (`spreadMs`) stay within. The target delta is `best - interval - cover - 3 ms`: the clock runs one
  interval behind the arrivals, plus the path's usual jitter, plus a margin. The few snapshots later than `cover` are
  drawn past the newest snapshot for a moment ("Past the newest snapshot" below).
- Late stretches. A delay over 40 ms is not jitter: it counts only on a path that keeps having such snapshots, and
  then `cover` is the largest delay of the window, at most 100 ms (`maxBehindMs`). A stretch is a run of late
  snapshots. A path keeps having them when the window holds two stretches 200 ms or more apart, or three
  (`orderStretches`) that follow each other sooner and are told apart by order: 50 ms (`stretchGapMs`) or more after
  the last late snapshot, with a snapshot that was not late in between (what a radio held back while it was off its
  channel arrives at once, the oldest first, and the last of it is not late; its next stay off the channel is
  another stretch). A single late burst, or the first snapshots of a level, do not move the clock (the plain rule
  stepped half way back and forward again). 40 ms is above what a client's own frames add when only read times are
  known (up to 17 ms at 60 frames a second, 33 ms at 30). The order rule is for the scan storms measured under
  "Drawn time" below (dark stretches of 100 to 158 ms with 17 to 40 ms between them for 2.7 s): counted only 200 ms
  apart such a storm is one stretch, the cover never engaged, and the clock ran past the newest snapshot in every
  dark stretch.
- Slew. The delta is a fraction and moves towards the target while the clock is read, by `difference / 250 ms` per
  millisecond, at most 10 % slower or 5 % faster than real time. Nothing is stepped: the clock never stands or leaps,
  and its time moves by the frame's real length in every frame. The drawn time ("Drawn time" below) is that time
  with its part below the millisecond (and the frame's own, "Client time" above) while the snapshots keep coming;
  the commands carry the whole milliseconds.
- Reset. As in the 1.3 rule, decided with the snapshot's own arrival: more than 500 ms from where this snapshot alone
  would put the clock (`offset - interval - 3`) sets the delta there, empties the window and puts the clock floor at
  the snapshot's time.

`IW2_CLOCK_PLAIN=1` gives the plain 1.3 rule (`ClientClock{0, 0}`). Tests: tests/test_net_gameclient.cpp
(`evenClockTests`: an even path at 20 and 60 snapshots a second, the step per frame 8.000 ms where the plain rule
gives 6 to 9; a client at 30 frames a second with read times and with arrival times, 82 and 53 ms behind the newest
snapshot at most; jitter of 0 to 12 ms; one lost snapshot. `burstyClockTests`: 220 ms dark out of every 520 ms, the
plain rule stands in 24 and leaps in 5 of 750 frames and is past the newest snapshot in 112, the even clock without
the 100 ms limit in none; one dark stretch; a client frame of one second; spikes of 85 ms. `stormClockTests`: the
scan storms, see "Drawn time") and tests/test_mplag.cpp
profiles `radio` and `spike` (the same paths between a real server and two clients; `radio` fails when the command
clock stands or leaps in a frame, `spike` when the watching client draws the walking one held and then moved at once).
`IW2_CLOCK_STRETCHGAP=<ms>` sets `stretchGapMs` (a value out of reach gives the rule of stretches 200 ms apart only).

Measured with tests/test_mplag.cpp (a real server, two clients at 125 frames a second, 20 snapshots a second, 30 s per
run; "seen" is the time between the walking client drawing himself at a place and the other client drawing him there,
median / 90 % / 99 %; "held" and "stepped" count the watching client's frames in which the walking player did not move
or moved more than twice his walk), the clock before this change (the 1.3 rule with a delay window and a slew for its
steps) against the even clock with the arrival times and the move past the newest snapshot:

| path | before: seen ms | held / stepped of 2100 | even clock: seen ms | held / stepped |
|---|---|---|---|---|
| `wifigood` (2-6 ms, jitter 5) | 82 / 90 / 106 | 3 / 0 | 82 / 85 / 87 | 0 / 0 |
| `wan` (40-45 ms, jitter 10, 1.5 % loss) | 167 / 200 / 244 | 26 / 9 | 171 / 175 / 178 | 0 / 0 |
| `wifiburst` (losses of 80-180 ms) | 118 / 186 / 213 | 91 / 103 | 112 / 141 / 178 | 90 / 94 |
| `spike` (85 ms dark every 500 ms) | 222 / 224 / 230 | 0 / 0 | 211 / 212 / 222 | 0 / 0 |

(The stretches of `wifiburst` lose the walking client's commands as well; what the watcher then sees is the server
moving him at once, which no clock of the watcher changes.)

**Limits (both mechanisms).** Everything the client does not predict comes from the server's state of him and is
drawn on the client's clock: his shots and their hits, a kill, a turret he uses and fires, the HUD of those. Measured
from a client on the internet against a dedicated server on a home connection whose ping varied a lot (5 to 200 ms,
38 ms on average): the server held that client's commands, so his command was acknowledged 215 ms after it was sent
at the median (49 ms with `IW2_CMD_PLAIN=1`), and his clock drew the other players 160 to 174 ms before the newest
snapshot (57 ms with `IW2_CLOCK_PLAIN=1`). The two added up for a shot: the server ran it later by the hold, and the
client draws its result later by the window. So both are limited now: the window never puts the clock more than 100 ms
(`ClientClock::maxBehindMs`) behind the window's least delayed snapshot, and the hold never exceeds 100 ms
(`CommandPlayout::maxHoldMs`, 250 before). Since then the hold has been taken out of a shot, a use and a grenade
altogether (section 10, "Actions are not held"); its limit is now the limit of how much later the others see his
movement. 100 ms keeps the spikes of 85 ms (the measured radio path) smooth: the
`spike` and `radio` relay profiles still pass and the clock never stands or leaps; the 220 ms dark stretches out of
every 520 ms are only partly smoothed: the clock runs past the newest snapshot in 130 of 750 frames there (112 with
the plain rule, none without the limit) and the hold covers 100 of the 220 ms. Against the same server, the client
with the limit drew the others 73 ms before the newest snapshot. Since the drawn time ("Drawn time" below) the lag
behind the clock comes on top of the window's 100 ms while a path keeps stopping the drawn time, 150 ms at most.

The figures of this and the next two paragraphs were measured with the earlier form of the clock (the 1.3 rule fed
through a delay window with the same 1500 ms, 40 ms and 100 ms, its steps spread over time); they are what the 40 ms
and the 100 ms were chosen by.

Spikes below 100 ms, measured between two machines on one LAN (the server and one client wired, the other client on
a radio path whose ping to the gateway was 2 to 4 ms with spikes of 70 to 95 ms about twice a second, no loss; 149 s,
both walking): the snapshots reached the radio client up to 126 ms late in 99 of 100 cases (292 at most), 270 gaps over
100 ms. With the 100 ms limit the window never engaged: the client's clock was past the newest snapshot in 1919 of
17891 frames (233 runs of five frames or more), and it drew the wired player held and then moved at once 175 times
(a step counts when it is more than 4.5 units longer than 220 units/s cover in that frame; 33 units at most). The
same arrival times fed to the clock with the 40 ms limit: 87 frames past the newest snapshot (6 runs), the drawn time
108 ms before the newest snapshot at the median instead of 39; the wired client's clock is the same with both limits
(39 ms, one frame past the newest snapshot of 36475).

The radio path is not always like that (minutes without a spike over 16 ms come in between), so the comparison was
played through the `spike` relay in front of the radio client, same binaries on both machines, 163 s each: with the
100 ms limit 1907 of 19250 frames past the newest snapshot and 97 such steps of the wired player; with the 40 ms
limit 2 of 19544 frames and no step, drawn 80 ms before the newest snapshot at the median instead of 31. On the radio
path itself while its ping had spikes up to 96 ms, with the 40 ms limit: 69 of 19184 frames past the newest snapshot,
1 step, drawn 97 ms before the newest snapshot (the wired client 38 ms as before). On the quiet radio path the limit
changes nothing (134 s: both clients drawn 36 ms before the newest snapshot, no step).

### Drawn time

openiw2 (`ClientClock::draw`, `GameClient::drawTime`; no 1.3 counterpart). The clock above is the command time. What
is drawn from the snapshots (the other players, the trajectories, the followed view, the entity events of the drawn
pair) is drawn at the drawn time:
- It is the clock's time (with the parts below the millisecond) while the snapshots keep coming.
- It never passes the newest snapshot's time + 30 ms (`GameClient::kExtrapolateMs`, "Past the newest snapshot"
  below): nothing is known past that, so it stops there while the clock runs on. The difference is the draw lag.
- When snapshots come again it does not leap to the clock. It goes on from where it stood and closes the lag by a
  tenth of the clock time that passes (`drawCatchRate`: everything drawn runs 10 % faster for ten times the lag),
  and it never goes back. Drawn at the clock, a player who was held is moved in one frame by all he walked meanwhile.
- The lag is at most 150 ms (`maxDrawLagMs`): with snapshots that stay away longer the drawn time follows the clock
  that far behind, so nothing drawn waits longer than that. A set clock (the first snapshot of a level, a reset)
  starts without a lag.
- The commands carry the clock's time, not the drawn time: the own movement and its prediction do not depend on the
  lag. While there is a lag the server's antilag rewind ("Antilag", docs/spec/mp-hud.md) puts the others where
  they were at the command's time, which is ahead of where this client draws them by lag x their speed (15 units at
  100 ms and a 150 units/s walk; at most 150 ms). That is the same mismatch a held player has without the lag (he
  is drawn where he was up to the whole dark stretch ago). After one stop it lasts ten times the lag. On a path
  that keeps stopping the drawn time (dark stretches longer than the cover and the 30 ms, one after the other) the
  lag stays for as long as that goes on: in the `radio` profile below the drawn time lies 151 ms before the newest
  snapshot instead of 103. So what is drawn from the snapshots can be up to the cover (100 ms) plus the lag
  (150 ms) behind the least delayed snapshots, and the last 150 ms of that are not covered by the antilag.
`IW2_CLOCK_DRAWLAG=0` draws at the clock as before (the limit of the lag set to 0).

Measured (a dedicated server on a wired Mac, the client on Wi-Fi in the same LAN, mp_carentan dm with 12 bots, the
client watching at 120 frames a second with 60 snapshots a second, 62 s): the client's radio left its channel in
storms, every 13.9 s about 17 times in a row for 100 to 158 ms with 17 to 40 ms between (a ping from the client to the
server or to the gateway showed 3 ms and, in the same rhythm, 40 to 140 ms for about 2.5 s; from the server to the
gateway 0 to 1 ms). 29 % of the frames lay within 400 ms of an arrival gap over 60 ms. In those frames the moving
players stood in 14.5 % of the frames and moved by more than twice their speed in 4.3 %; their speed was more than
30 % off in 23.7 % (outside those stretches: 0.02 %, 0.16 % and 1.1 %, as on a listen server). The server's frames
were on time (late by 2 ms at most).
The same storms through the relay of tests/test_mplag.cpp (profile `scanreal`) in front of a real client, 56 s, the
frames within the late stretches (24 % of all):

| | stood | step over twice the speed | speed off by over 30 % | yaw step change, 99 % |
|---|---|---|---|---|
| drawn at the clock, stretches 200 ms apart | 16.4 % | 6.0 % | 27.6 % | 21.6 deg |
| stretches by order, drawn time | 1.3 % | 0.3 % | 4.8 % | 5.0 deg |

The draw lag was 4.1 ms on the average over the run (over 1 ms in 11 % of the frames, 97 ms at most); the drawn time
lay 19 ms before the newest snapshot at the median and 112 ms in one frame of twenty (the cover of the late stretches,
which lasts for the window after a storm). What still stands: the part of a dark stretch that the cover (100 ms) and
the 30 ms do not bridge. Outside the storms the clock changed nothing (0.05 to 0.06 % stood in both runs). On a quiet
path between the same two machines the lag was 0 in every frame of 56 s. (The storms themselves were gone from the
radio path when the change was ready, so the path itself was measured only before; the relay run drawn at the clock
reproduces its figures: 16.4 against 14.5 % stood, 6.0 against 4.3 % stepped.)
What the order rule costs on paths without storms, from a simulation of the clock alone (60 snapshots a second, 120
frames a second, 60 s; "behind" is the drawn time behind the server's time on the average, "stood" and "leapt" count
the frames of 6900 in which the drawn time did so):

| path | before: behind / stood / leapt | now: behind / stood / leapt |
|---|---|---|
| the scan storms | 30 ms / 579 / 77 | 55 ms / 81 / 0 |
| jitter 0..5 ms | 25 / 0 / 0 | 25 / 0 / 0 |
| 40 ms, jitter +-10, 2 % held 15..35 ms more | 51 / 0 / 0 | 52 / 0 / 0 |
| jitter 0..60 ms, even | 64 / 0 / 0 (past the newest snapshot in 1061) | 80 / 0 / 0 (in none) |
| delays with an exponential spread, 33 ms on the average, 200 at most | 87 / 1548 / 316 | 135 / 236 / 0 |
| the same with 60 ms on the average | 123 / 3352 / 492 | 169 / 511 / 0 |

So a path whose delays vary by more than 40 ms again and again (the last three rows) is drawn up to 50 ms later than
before: single late snapshots a few times a second now count as stretches, where they had to be 200 ms apart. No
relay profile covers such a path; the price was accepted for what it removes (the stops and leaps of the same rows).

The existing relay profiles, 10 s each, before and after ("seen" median; the drawn time before the newest snapshot):
`wan` 139 to 146 ms and 20 ms before, 135 to 145 ms and 22 ms after; `spike` 195 and 82 before, 199 to 202 and 85 to 90 after;
`loopback` 37 and 15, 39 and 14. `radio` (220 ms dark out of 520): the walking player stood in 202 of 724 drawn frames
and stepped in 43 before, 159 of 761 and 29 after, drawn 151 ms before the newest snapshot instead of 103 (the lag
added to the cover); what is left there is his own commands arriving in bursts.
Tests: tests/test_net_gameclient.cpp (`stormClockTests`: the storms above at 60 snapshots a second and 8 ms frames, 60
s; drawn at the clock with stretches 200 ms apart the drawn time stands in 598 frames of 7187 and leaps in 77, by
order alone in 277 and 39, the drawn time in 79 and none, its largest step 8.8 ms, the lag 6.6 ms on the average and
106 ms at most; the lag closed 2 s after a storm; two dark stretches in a row leave the cover alone, three take it
to the limit; snapshots late by a random time, 33 ms on the average: drawn at the clock 19 leaps in 60 s, the drawn
time none and never back; one dark stretch; snapshots that stop for good: held at + 30 ms,
then 150 ms behind the clock; a restart clears it. `pastNewestTest`: the drawn time stops at + 30 ms while the
command time goes on) and tests/test_mplag.cpp profile `scan` (ctest `mplag_scan`, 20 s: the storms every 6 s on
the watching client's path between a real server and two clients: fails when the watcher draws the walking player with a step that makes up for
held frames more than once per 10 s, or without a move in more than 6 % of the frames; drawn at the clock it stood
in 16 to 20 % and stepped 9 to 21 times in 10 to 20 s).

### Past the newest snapshot

openiw2 (no 1.3 counterpart; "Client time" above: the 1.3 client holds a player where the newest snapshot has him).
While the drawn time lies past the newest snapshot (a snapshot later than the clock's `cover`, a lost one), the other
players are drawn on along the velocity their entity carries (pos.trDelta), for at most 30 ms
(`GameClient::kExtrapolateMs`); the drawn time stops there ("Drawn time" above), so after that they are held. The
next snapshot continues from there when the
player kept his velocity; when he turned or stopped, the drawn place is off by at most the distance he covers in that
time (5.7 units at 190 units/s) for the frames until the snapshot comes. A dead player and the followed view of a
spectator are not moved. The commands carry the clock's time as always, and the server's antilag rewind takes the
players' places at that time from what it had of them then ("Antilag", docs/spec/mp-hud.md), so a shot at a player drawn
this way is tested against where he was, not against the guess; the two differ only by the error of the guess.
`RemoteView::extrapolate` (src/netgame/remoteview.h) and `GameClient::pastNewestMs`; tests/test_net_gameclient.cpp
(`pastNewestTest`) and the `wan` profile of tests/test_mplag.cpp (the table above: 26 held frames before, none after).

### Commands on a bursty path

VAs in the 1.3 Linux dedicated server. What the original does when a client's commands arrive unevenly:
- The commands run when their packet is read ("Command steps" below), so after a late stretch the server runs the
  whole backlog in one frame. Nothing in the command loop 0x8091091..0x8091147 or in the client think spreads it.
- `g_smoothClients` (boolean, default on, registered at 0x8108b55): after a client think (0x80f646f) and at the end
  of a client's frame (0x80f7878) the player's entity state is written by 0x80f56f8 instead of the plain writer
  0x80dfcc2: position trajectory type 3 with the player state's origin as base, its velocity as delta, the player
  state's `commandTime` as start time and a duration of 50 ms; angle trajectory type 1 with the view angles. The
  client evaluates it at the snapshot's time ("Client time" above), so a player is drawn where his velocity carries him
  from his last command to the snapshot, 50 ms at most. A client's command time is always further behind than that
  (the clock runs one snapshot interval + 5 ms behind the newest snapshot, plus the round trip: measured 55 ms at
  least on the loopback, 63 over the radio path above), so the 50 ms are always used up: the projection is a constant
  lead and hides no late stretch.
- `g_synchronousClients` (boolean, default off, 0x8108581; in the system info configstring): when on, the think on a
  packet is skipped (0x80f6694) and the per-frame client routine (0x80f66c8) runs the think once per server frame
  with the command's time set to the level time. That mode moves every player evenly but takes the commands' own
  times away (`TODO(spec)`: what the client does with the dvar; the original's client prediction is assumed off then).
So with the defaults a player whose commands come in bursts stands and then moves at once for everyone, in the original
as well; the client's own send gate ("Command redundancy" below: every frame on a LAN, `cl_maxpackets` otherwise) does
not change that. Measured in the run above: the radio client's command time was 76 ms behind the snapshot at the
median and 167 ms in one snapshot of ten (282 in one of a hundred); the wired client drew him held and then moved
at once 103 times (counted as in "Client time: the even clock"; 24 units at most), while its own clock was never
past the newest snapshot.

openiw2 (src/net/server.cpp, `CommandPlayout`; no 1.3 counterpart): the server holds such a client's commands back
by the size of his late stretches and runs them on an even schedule.
- Per command packet the server notes the newest command's time minus the receive time. A packet is late when that
  value lies more than 40 ms below the highest one of the 500 ms before it (not of the whole window as on the client:
  the command times follow the client's clock, which slides by tens of milliseconds over seconds after the first
  snapshot of a level or when it moves behind a path's late stretches, and that is not a delay of the path). Two separate
  stretches of late packets (200 ms or more apart) within 1500 ms make the path bursty, and so do three stretches
  told apart by order (50 ms or more after the last late packet, with a packet that was not late in between: the
  rule of the client's clock, "Client time: the even clock" above, for the same scan storms); the window is looked
  at once per server frame. Packets read after a pause of more than 30 ms between two socket reads (a long frame of the
  server itself) are left out. The receive time of a packet that came during a poll's wait is its arrival (the time
  of the wait's start plus the time to the read minus the packet's age from the socket's receive timestamp,
  `net::packetArrivalMs`); one that was waiting already gets the poll's time. Before, every packet of a poll got the
  poll's time: when the server's process was stopped inside the wait (a busy server host), the packets that came
  meanwhile looked up to the stop's length early, the next ones late against them, and an even path was held as a
  bursty one (1 to 3 holds per 10 s with the process stopped for 20 to 80 ms every 0.2 to 1 s; none since). Otherwise, and for every client with `IW2_CMD_PLAIN=1` in the server's environment,
  the commands run on arrival as in the original.
- While the path is bursty the accepted commands (the command loop's tests are made on arrival) wait in the client's
  queue, all but those that carry an action ("Actions are not held" below). Before each game frame the server runs
  those whose time is not after `frame time - least delay - hold`
  (the least delay of the last 500 ms). The hold moves towards the largest lateness in the window (100 ms at most, see
  "Limits" below; 250 before): up by at most half of the
  real time that passes, down by a tenth, so the player is never stopped or moved at once by the hold itself. When the
  path is even again the hold runs down to 0 and the commands run on arrival again.
- A jump of the server's own time runs the waiting commands at once and starts the window again; a new map and a
  dropped client discard them. More than 64 waiting commands run at the next frame whatever their time (the limit of
  the hold at a high frame rate: a 1.3 client predicts from its last 128 commands; openiw2's client keeps 512).
The player then moves the same distance in every snapshot, for every other client and for the server's own hit
tests. The price is paid by the client on the bursty path: the server's place of him is older by the hold, so he can
be hit where he no longer sees himself, as with a higher ping. What he does (a shot, a use, a grenade) is not kept
back with his movement ("Actions are not held" below; until that rule every command waited and the answer to a shot
came up to 100 ms later). His own
view is not changed: the prediction starts from the snapshot's `commandTime` and replays the commands the server has
not run, and the antilag rewinds to the command's own time. What he predicts against things that move (another
player's body in his way) is run by the server that much later, against a later place of theirs, so a bump into
another player is corrected more often and further (in one run of two players circling through each other, with an
earlier build of the hold: 90 corrections over 1 unit, 30 units at most, against 21 and 10 without the hold; none in
the runs where they did not meet). Not done on the watching client instead (drawing a player ahead along his velocity while his commands are missing):
that draws him where the server does not have him, so shots at the drawn player miss, and it steps back when he
turned or stopped in the late stretch.

**Actions are not held** (`CommandPlayout::accept`, called by `Server::parseMove`). The hold is for the player's
movement as the others see it. What he does is answered by the server, and no prediction replaces the answer: the
hit of a shot is shown by the gametype's damage feedback element and its sound, both made in the command run that
did the damage (`_damagefeedback.gsc:25-33`, started from the damage callback at `dm.gsc:274`); a use by the door, the
gun or the item; a grenade by its flight. Held like the movement, a shot in a scan storm and in the up to 2.5 s after it
(the window's 1.5 s and the second in which the hold runs down) ran up to 100 ms late, and its answer then often
missed the stretch in which the radio was on its channel and waited for the next one.
- A command carries an action when one of the buttons attack (0x1), melee (0x4), use (0x8), use / reload (0x20), frag
  (0x10000) or smoke (0x20000) is down in it or was down in the command accepted before it (the release counts: a
  held grenade leaves the hand with it), or when its weapon byte differs from that command's (a weapon change).
  These are the buttons the server's weapon step and its use test read (src/netgame/netcombat.cpp).
- Such a command runs when its packet is read, as in the original. Before it, in the same pass, the waiting commands
  of that client run in the order they were accepted. Nothing is skipped or run out of order, so the state the
  action starts from is the one his earlier commands left (his place, his sights, his weapon's timers), which is the
  state his own prediction acted in.
- The hold is 0 from then on, and for 300 ms after the arrival of the last such command (the tail) none of his
  commands waits, however the path delivers.
- After the tail the hold may come back: from 0, by the usual rise (at most half of the real time that passes, so
  the player moves at about half his pace at the least and is never stopped or moved at once by it), and only up to the
  largest lateness of the packets that came late after the last action. What the window remembers from before no
  longer counts. Without that, on a path that has become even again, the hold would rise during the tail's rest of
  those 2.5 s only to be let go by the next shot: the player would slow down and step forward with every shot on a
  path that delivers evenly (`playoutTests`: an even path after dark stretches, three shots; the hold stays 0 after
  the first and every frame moves him by a frame's worth).
- Everything else waits as before: movement, view angles, stance, lean, jump, reload (0x10), the sights (0x1000),
  hold breath, binoculars. The client predicts those and nothing comes back from the server for them that the
  player waits for; the queue keeps their order, so when an action is let through the server has raised the sights,
  changed the stance and finished the reload as the commands said. A change of the sights was considered as an
  action and left out for that reason: it would let the hold go whenever a walking player aims and make nothing
  arrive sooner.
  The user command's byte after the weapon (section 6, `offhand`; the name is inferred) is not looked at: the server's
  think does not read it, the grenades come by their buttons.
- `IW2_CMD_ACTION=<ms>` in the server's environment sets the tail; `-1` turns the rule off (docs/debug-flags.md).

What the others see of a player who acts: with his first action he moves at once by what was waiting, at most the
hold's 100 ms of his movement (19 units at a walk; more only where the path had just delivered a late stretch, which
without the hold moves him at once as well). While he goes on and for the tail he moves as his path delivers, as
without the hold; between actions further apart the hold comes back as described.
The return of the hold is no step: it rises by at most half of the real time, so the waiting commands still run at
about half the pace (`playoutTests`: 20 to 60 ms of commands per 50 ms frame while it comes back, the commands 8 ms
apart), and the one step is the one at the action.

The tail. No action waits whatever the tail (`playoutTests`: tails of 0 to 1000 ms); it decides what happens to
the commands between two actions. Without a tail the hold starts to come back with the command after the shot: 200 ms
later the player's movement (his step back behind the corner) is run up to 100 ms late again, and a quick series lets
waiting commands go with every shot, each time a step of the player for the others. A long tail never lets the hold
come back between shots that are far apart. `playoutTests` (the scan storms below, 550 server frames; 161 of them
without commands when nothing is held, 44 with the hold and no action) gives per pace of fire and tail the frames
without commands / the times an action let waiting commands go:

| a shot every | tail 0 ms | 100 ms | 200 ms | 300 ms | 500 ms | 1000 ms |
|---|---|---|---|---|---|---|
| 250 ms | 140 / 43 | 140 / 43 | 159 / 20 | 161 / 17 | 161 / 0 | 161 / 0 |
| 400 ms | 116 / 29 | 116 / 29 | 136 / 29 | 150 / 27 | 161 / 0 | 161 / 0 |
| 700 ms | 85 / 20 | 85 / 20 | 94 / 20 | 109 / 20 | 146 / 20 | 161 / 0 |
| 1300 ms | 67 / 13 | 67 / 13 | 71 / 13 | 77 / 13 | 95 / 13 | 142 / 13 |

300 ms is used. It covers a self-loading rifle fired as fast as it is usually clicked (three to four shots a second:
one step for the series instead of one per shot), it leaves the player the 300 ms after his last shot with his
movement run on arrival, and a slow weapon (a bolt rifle's 1.3 s) keeps most of the hold's work between its shots.
The figures move little between 0 and 300 ms: the larger part of the price is the release itself and the 200 ms of
the rise, which no tail saves.

The price is the walk of a player who fires in a storm, as the others see it. Measured through the relay
(tests/test_mplag.cpp profile `scana`: the storms on the walking client's path, about 2.7 of every 6 s; the walking
client fires with `IW2_LAG_AFIRE`; 60 s, one run each), the watcher's drawn frames in which the walking player did
not move / moved by more than 2.5 units (the largest step) / how much later the watcher draws him than he drew
himself (median):

| the walking player | without a move | with a step | seen later by |
|---|---|---|---|
| does not fire | 4.1 % | 2.7 % (8.8 units) | 137 ms |
| a shot every 1300 ms | 11.5 % | 5.0 % (17.6) | 103 ms |
| a shot every 700 ms | 15.9 % | 5.9 % (15.3) | 87 ms |
| a shot every 400 ms | 22.2 % | 6.2 % (16.9) | 82 ms |
| attack held | 22.3 % | 5.6 % (17.0) | 79 ms |
| a shot every 400 ms, tail 0 | 17.1 % | 6.2 % (16.2) | 91 ms |
| a shot every 400 ms, the rule off (`IW2_CMD_ACTION=-1`) | 4.2 % | 2.7 % (8.9) | 137 ms |
| does not fire, nothing held (`IW2_CMD_PLAIN=1`) | 21.8 % | 5.6 % (19.1) | 79 ms |

So a player who keeps firing through a storm moves for the others as he did before the hold existed (and is seen as
early as then); the slower he fires, the more of the hold is left, and a player who does not fire keeps all of it.
Not done to save that: running the action ahead of the waiting commands (the shot would start from a place and a
view up to 100 ms old, not from where the player aimed), and holding only the place the others are shown while the
commands run on arrival (the lag of "Player positions in a snapshot" below grown to the hold's size: the others'
hit tests would have to follow the shown place; a larger change, open).

Measured through the relay (tests/test_mplag.cpp profile `scan` with `IW2_LAG_HITMARK=1`: the storms on the
shooter's path, a self-loading rifle tapped every 400 ms for 40 s at a walking player who cannot die; from the attack
press to the drawn frame that reads the snapshot with the marker's new fade, hits only, 53 to 58 of 100 presses):
with the rule 24 to 26 ms at the median and 118 to 142 ms at the 90 % point (nine runs), no attack press held by the
server's trace; with the rule off (`IW2_CMD_ACTION=-1`, four runs) 112 to 117 ms and 187 to 201 ms, 69 to 72 of 100
presses held; with nothing held at all (`IW2_CMD_PLAIN=1`, one run) 24 ms and 125 ms. What is left at the 90 % point
is the path itself: a press made in a dark stretch leaves at its end. The ctest `mplag_hitmark` fails over 45 ms at
the median or 160 ms at the 90 % point, when an attack press was held, or when the server's hits (its hit sound
commands, which are reliable) and the markers in the shooter's snapshots differ in number.

Measured with the two machines above (the wired client's view of the radio client, steps counted as in "Client time
on a bursty path", 163 s each): through the `spike` relay 44 with the commands run on arrival and 3 with the hold
(12 units at most); the radio client's command time was 205 ms behind the snapshot at the median instead of 80 (the
hold and the larger delay of his own clock). On the radio path itself while its ping had spikes up to 96 ms, with an
earlier build of the hold (late against the whole window): 1 step, the command time 238 ms behind (76 before). On the
quiet radio path no client was held and the command times stayed where they were (69 ms). Only the dedicated server
was measured; a listen server reads its socket once per drawn frame, so a host below about 33 frames a second leaves
every packet out (the 30 ms rule) and never holds.
A long frame of the client itself is no late packet: the packet after it carries a command with the client's time of
the moment it was sent, so nothing is held (`playoutTests`: 300 ms without a packet, twice).
Scan storms on the walking client's path (tests/test_mplag.cpp profile `scana`, 20 s, a storm every 6 s; the watcher's
path even; two to four runs each): with the stretches counted 200 ms apart the server held nothing in the storms,
and the watcher drew the walking player without a move in 16 to 30 % of the frames and with a step in 4 to 8 % (13 to
16 units at most); by order the hold starts with the third dark stretch of each storm: 3 to 5 % without a move, 2 to
3 % with a step (6 to 8 units at most).
What is left is the part of the dark stretches over the 100 ms of the hold. `playoutTests` has the same storms: of
550 server frames the player got next to nothing in 161 and more than two frames' commands in 85 without the order
rule, in 44 and 16 with it.
The player in the storms pays for it with later answers to his own commands, not with corrections of his view
(measured: a real client that walks and turns for 64 s in a 12-bot game through the relay's `scanreal` storms, 27 % of
its frames in late stretches): without the order rule the server held nothing, the newest command of the client was
23 / 122 / 168 ms ahead of the last one the server had answered (p50 / p95 / p99) and the prediction replayed 3 / 15 /
20 commands per frame; with it 31 % of the snapshots were sent with a hold (100 ms at most), the answers were 25 /
180 / 240 ms behind and 3 / 22 / 29 commands were replayed. The view was corrected by more than 1 unit once
without the rule (4.7 units) and twice with it (5.8 and 3.6 units). (A client that only moves; an action and the
tail after it are answered on arrival, "Actions are not held" above.)
Tests: tests/test_net_server.cpp (`playoutTests`: 85 ms
dark out of every 500 ms, the last command run moves on by 0 to 104 ms per server frame on arrival and by 48 to 56 ms
with the hold; an even path never holds, nor one whose client clock slides by 60 ms in 2 s; the hold runs down when
the path is even again; `playoutActionTests`: which commands carry an action; a shot under the full hold runs at
its read behind the waiting commands in their order, nothing waits in the tail whatever the path does, the hold comes
back from 0 without a step and holds again; the rule off; two shots 250 ms apart let go once; a tail of 0; an even
path after dark stretches is not held again; the storms with a shot every 250, 400, 700 and 1300 ms and the table of
tails above, every command run once and in order; `playoutServerTest`: the same through `Server::parseMove` on a path
of the in-memory network, a shot in a packet behind a lost one, and the rule off) and tests/test_mplag.cpp profile
`spike`; profile `scan` with `IW2_LAG_HITMARK=1` (ctest `mplag_hitmark`: the press to the hit marker at the median
and the 90 % point, no attack press held by the server's trace, as many markers as hits).
tests/test_mppredict.cpp (a client on the loopback)
must see no hold: its prediction runs without the weapon's speed scale and is right only over the one or two commands
a loopback server has not run yet.

### Frame clock

The cgame reads one time per drawn frame, cg.time (0xf708dc): it lies between the two snapshots it interpolates (0x4a4c10, 0x4a4070).
openiw2 (src/game/clienttime.h, `clientRenderTimeMs`; `clientTimeMs` in the viewer): world time minus one server frame plus the
interpolation fraction of that frame, in the local game and on a network client alike. It equals the world time at fraction 1, is
never negative and never goes back across a tick (tests/test_clienttime.cpp). World time and fraction are always the pair stored by
the same frame's tick loop: code before the loop reads the previous frame's value.

What moves continuously reads this clock, not the 50 ms world time, which would step at 20 Hz: the landing dip and the step offset
(0x4ae6c7, 0x4addb0; tests/test_mplanding.cpp), the damage kick, the shell shock's view kick, mouse and blend, the fog, screen blur
and screen fade update, shader and water time, the compass springs and pings, HUD fades and HUD element fades and clocks. The clock
runs up to one frame behind world time, so a client-side stamp read on it is taken on it too (a world stamp would give a negative
time: the blur overshoots, the damage kick flips, the landing dip is cancelled). A stamp from the game, in level time (the shell
shock's start, HUD element times, objective rings, compass pings) stays as it is and is read clamped (`game::elapsedMs`), so the
effect waits until the clock reaches that frame (`TODO(spec)`: inferred from cg.time lying between the snapshots; the order of the
snapshot transition against these reads is not documented). Decisions rather than animation stay on world time: `scr_fade`'s test for an instant fade, the shock's movement flag, its
sounds. `TODO(spec)`: the time the `scr_fade` command itself compares in the original (0x4bec8c).

A network client moves the snapshot's times onto this clock with the offset between it and the client time above
(`heldClockOffset`). The offset is held within 16 ms: both clocks run with real time, and a per-frame or per-snapshot difference
would make a stamp saw by up to one frame.

The client does not assume the server's frame length: the time delta rule works on the observed snapshot spacing, snapshots are
interpolated by their own times, and the search for a re-based trajectory spans the two snapshots of the pair. Its own world
ticks locally at 50 ms; only the offset above ties it to the server's times.

### Command redundancy

The client builds one user command per frame and sends a packet when its send gate opens (VA 0x408c72..0x408ce8 in the
patch 1.3 MP executable): to a LAN or loopback server (the address test at 0x467100) at once, otherwise only when
`1000 / cl_maxpackets` ms have passed since the previous packet. `cl_maxpackets` defaults to 30 (10..100, 0x410c50) and
`cl_packetdup` to 1 (0..5, 0x410c9b). A packet carries every command made since the packet sent `cl_packetdup + 1`
packets earlier (0x408fd7: the command number now minus the one recorded with that older outgoing packet), capped at 32
with a warning. So a lost packet is covered by the next one, but a longer stretch of losses loses commands; the server
then runs the next command it gets with one step over the gap (at most 200 ms, `usercmdStep`). The client keeps the last
128 commands (openiw2: 512, "Commands on a bursty path").

openiw2: one packet per frame on every address, carrying the commands of the last 200 ms (at most 32, the server's
limit). At a high frame rate the original's two-packet window covers only a few milliseconds; measured through a relay
with Wi-Fi-like burst losses (tests/test_mplag.cpp, profile `wifiburst`), commands lost in a burst moved the server's
player differently from the prediction (corrections up to 29 units, drawn as a snap back); with the 200 ms window the
largest correction was 3.4 units. The server already skips commands it has run, so the repeats cost only bytes.

### Server cadence

The dedicated server's loop waits for packets for at most 5 ms per pass, and the pass runs the due frames with the
time taken before the wait. openiw2 let that wait run past the frame's due time, so a frame and its snapshots started
up to 5 ms late; the wait now ends when the next frame is due (the 1.3 server sleeps until its next frame as well).
Measured on a quiet internet path (ping 6 ms, a bolt rifle tapped in single commands): from the read of the packet
with the attack press to the snapshot that carries the shot, 0..48 ms (median 31) before and 1..49 ms (median 29)
after: that wait is the 20 Hz frame (the commands run when they are read, the snapshot follows the next frame), as in
the original. `IW2_NET_TRACE=1` prints it per press (`NETTRACE shot`).

A snapshot goes to every active client after each game frame (the message pass follows the frame; one snapshot per
server time, so their serverTimes are spaced by the frame, 50 ms at sv_fps 20, and a late server frame yields one
snapshot with the caught-up time, never two with the same time). A client that asks for more gets snapshots between the frames
("Snapshot rate" below). openiw2 sends a message every second to a client
whose host stopped stepping its world (its pending server commands). The `snaps` and rate limits of a client that
is not on the LAN are in section 4a ("Cadence").

### Snapshot rate

openiw2 (src/net/server.cpp, src/netgame/worldgame.cpp; no 1.3 counterpart: the 1.3 server sends at most one snapshot
per game frame, "Server cadence" above, and clamps `snaps` to 30). The game frame stays 50 ms (`sv_fps` 20: the
scripts' waits, the think times, the bots, the missiles and the animation all step with it), but a client may get
snapshots between two game frames. What a player does is not tied to the frame: his commands run when they arrive
("Command steps" below) and move him, fire his weapon and change his player state at once. Only the snapshot made the
other clients, and himself, wait for the end of the frame: 0 to 50 ms, 25 on average, before the 50 ms the receiving
client then needs between two snapshots.

- `sv_snaps` (server dvar, openiw2; default 60, 20 to 100) is the snapshot rate the server offers. The frame is cut
  into `sv_snaps * frame / 1000` equal steps (3 at 60: 0, 16 and 33 ms after the frame; whole milliseconds), and the
  server's wait for packets also ends at the next step.
- A client asks with the userinfo key `snaps` as before (openiw2's client: 60, `IW2_SNAPS` overrides; a 1.3 client
  sends 20 and can ask for 30 at most, section 4a). A client that asks for more than 30 gets, while `sv_snaps` gives
  more than one step per frame, a snapshot at every step that is at least `1000 / snaps - 2` ms after its last one
  (`snaps` clamped to `sv_snaps`), on every address; for a remote address the rate limit of section 4a applies on
  top. Every other client gets one snapshot per game frame, exactly as before, and nothing below applies to it: the
  two kinds can play on one server.
- The snapshot's `serverTime` is the frame's time plus the step's offset. Event entities and the event rings are
  numbered, so a snapshot that repeats them is no new event.
- Missiles and falling weapons move in the game frame, and a bounce re-bases their trajectory when the frame that
  holds it has run: up to 50 ms after the hit. A client that draws 20 ms behind the newest snapshot would run the old
  path through the wall until that frame's snapshot comes. So the client draws the models with a trajectory
  `50 ms - snapshot interval` behind the players' drawn time (`RemoteView::trajectoryDelayMs`; nothing with one
  snapshot per frame), which is as far behind the frames as a client with one snapshot per frame draws them, and
  looks for the re-basing through all later snapshots it holds, not only the next one (section 11 "Trajectories").
- The player's own state in his snapshot is the state after his last command, as always: his command is now
  acknowledged within one step, not one frame (so his prediction replays fewer commands, and what he does not
  predict, a hit, a kill, the turret he took, reaches him sooner).
- The other players in such a snapshot (`WorldGame::prepareSubFrame`):
  - a network client is where his walk was at `snapshot time - lag` ("Player positions in a snapshot" below: the same
    even sampling, at the step's time; the lag window and its fall are counted in snapshot time, 3 s and 1 ms per
    50 ms);
  - a client the game frame moves (a bot) is on the straight way from where the frame before left him to where the
    last frame left him, by the part of the frame that has passed, his yaw likewise. So a bot is sent one frame later
    than a per-frame snapshot has him (which the shorter snapshot interval about makes up for: 50 + 17 ms against
    50 + 5 ms behind the newest snapshot plus the frame he waited in), and moves evenly through the steps. A bot that
    spawned in the frame, was placed elsewhere since, or moved more than 100 units is sent where he is. Not done: a
    bot that dies is drawn up to one frame of his way short of where his body then lies;
  - the listen host's own player is where he is (the host moves him every drawn frame).
- Held commands ("Commands on a bursty path") run when they are due at every pass of the server's loop, not only
  before a game frame.
- A killcam spectator gets the per-frame snapshots (the archive has one frame per game frame); the client's clock
  follows the change of the interval.
- A spectator that follows a player live keeps the snapshots between the frames. The followed client's player state
  in them (`World::mpFollowRecordAt`) is on the straight way from his record at the end of the frame before to the one
  at the end of the last frame, by the part of the frame that has passed (place, eye and view angles, the view state
  with its bob, lean and view heights; the rest, his event ring included, of the older record): a frame later than a
  per-frame snapshot has him, as the other players' places above. The newer record alone across a respawn. So every
  snapshot carries a new state for the follower's interpolation, and the snapshot rate, and with it the client's
  clock, does not change at the start or the end of a follow (docs/spec/mp-spectate.md "Interpolation of the
  followed view").
- Antilag. The frame archive holds one place per client and frame, and a shooter with these snapshots drew the players
  between two snapshots a step apart. So the places of every such snapshot time are kept for 1200 ms
  (`game::PlaceHistory`, one entry per step with every active client's place as sent), and the rewind for a shooter
  whose last snapshot was of this kind takes each client's place between the two entries around the command's time
  (the newest entry's place for a later time, also within the last frame: the newest snapshot's place is not the live
  one). Bots, the host and other network clients are all rewound to what was sent. A shooter with per-frame snapshots
  is rewound through the frame archive as before ("Antilag", docs/spec/mp-hud.md).
- A listen server reads its socket once per drawn frame and its world steps on the host's clock: the step is the time
  since the host's last world frame was seen, so its clients get a snapshot per drawn host frame at most.

Not changed: the game frame itself. What only the frame does is still 0 to 50 ms late and stepped at 20 Hz: a bot's
decisions, a map turret's fire, a missile's bounce, a trigger, a script's reaction to a kill.

Why not a shorter game frame (a real `sv_fps` above 20): the frame length is built into the game on both sides of the
port (the script waits count 50 ms frames, the animation, the missiles, the turrets and the bots step 0.05 s; about 70
places, 45 of them on the dedicated server's path, and a frame that does not divide 50 ms makes `wait 0.05` inexact),
and a game frame with 17 bots takes 6 ms at the median and 19 ms in one frame of a hundred on the measured server
host, so 60 frames a second do not fit. The snapshots between the frames give the clients what a shorter frame
would give them for everything a player does, without either cost.

Measured with tests/test_mplag.cpp (a real server, two clients at 125 frames a second; "seen" is the time between the
walking client drawing himself at a place and the other client drawing him there, median / 90 % / 99 %; "ack" the time
from sending a command to the snapshot that acknowledges it, median), `sv_snaps` and both clients' `snaps` at:

| path | 20: seen ms | ack | 60: seen ms | ack | 100: seen ms | ack |
|---|---|---|---|---|---|---|
| loopback | 66 / 70 / 70 | 42 | 37 / 50 / 55 | 17 | 30 / 38 / 47 | 16 |
| `wifigood` (2-6 ms each way, jitter 5) | 83 / 87 / 87 | 41 | 53 / 59 / 60 | 25 | 46 / 51 / 54 | 17 |
| `wan` (40-45 ms each way, jitter 10, 1.5 % loss) | 171 / 176 / 182 | 132 | 137 / 144 / 161 | 99 | 132 / 136 / 140 | 99 |

A watcher with `snaps` 20 on a server that offers 60 sees the walker as on a 20 server (65 ms), whatever the walker
asked for. Between two machines on one LAN (the server on one, both clients on the other over a radio path while it was
quiet: ping 3.5 ms, deviation 0.5 ms): 69 ms at 20, 38 to 41 ms at 60 (three runs) and 33 to 34 ms at 100 (two
runs). A real openiw2 client at 120 frames a second watching a walking client over that path, the build before
the even clock and this change against this one: its drawn time 37 ms behind the newest snapshot at the median (61 in
one frame of a hundred) against 11 (19); the drawn speed of the walker on a steady straight walk off its mean by
0.8 % at the median, 11 % in one frame of twenty and 14 % in one of a hundred, against 0.2 %, 2.1 % and 3.9 %.
The server's read of a fire command to the snapshot that carries the shot (`NETTRACE shot`): 24 ms at the median and
49 at most at 20, 8 and 16 at 60.

The cost, with 17 bots on the server: a client's snapshots are 447 to 516 bytes at the median at 20 a second (9 to
11 kB/s) and 331 at 60 (22 kB/s; a snapshot is a delta of a newer one, so it is smaller), 328 at 100 (31 kB/s, where
the game frames leave time for 84 of the 100). The client therefore asks for `rate` 90000, the server's limit: with
25000, the highest value of the 1.3 client's menu, a remote client on a server with 12 bots got 43 snapshots a second.
The server process with 8 network clients and 9 bots took 22 % of one core at 20 and 33 % at 60. A delta base stays
within the 28 messages of section 4a also at 100 a second on the `radio` path (220 ms dark: 2696 of 2698 snapshots
came as deltas). The game frame itself now shows: while it runs (6 ms at the median, up to 32 ms with 17 bots) no
packet is read and no step is sent, so a step that falls into it is skipped.

Tests: tests/test_net_server.cpp (`snapshotRateTest`: the steps and their times for `snaps` 60 and 20 on one server,
one preparation per step, a client taken out of the steps and put back), tests/test_eventrack.cpp (the places at the
steps are the walk at those times), tests/test_placehistory.cpp, tests/test_mpantilag.cpp (every shot of the antilag
test again with `snaps` 60; `subFrameTest`: on a listen server with a walking client and a bot, the places a watching
client draws between two snapshots against the place the server rewinds to for that time: equal) and the profiles of
tests/test_mplag.cpp, which run with 60.

### Player positions in a snapshot

VAs in the 1.3 Linux dedicated server unless marked MP (the patch 1.3 MP executable). A player moves when his commands
are read ("Command steps" below), and a snapshot carries him where his last command left him. That command's time is
not a fixed distance from the snapshot's time: the client makes one command per drawn frame (MP 0x409da0) with its
client time (MP 0x408aa2), the server frame takes whatever has arrived, and the two rates beat. Measured on the
loopback and between two machines (the clients on a radio path while it was quiet: ping 5 ms, deviation 0.5 ms) with
two openiw2 clients at 120 frames a second:
a 50 ms snapshot carried 6 commands of a walking player in three snapshots of four and 5 or 7 in the others (1 to 4
for a scripted test client with frames of 16 to 18 ms), so the snapshot's time minus the player's command time moved between 63 and
72 ms. The watching client draws him between two snapshots by their times ("Client time" above), so he covers 42, 50
or 58 ms of his walk in 50 ms of the watcher's time: on a steady straight walk the drawn speed of a frame was off
the mean of the 150 ms around it by 16 % in one drawn frame of twenty and by 24 % in one of a hundred; one
command more or less is 1.6 units of a walk at 190 units/s. A jittering path of the walking player widens the spread
by its jitter. The path of the watcher adds nothing to it (the same figures on the loopback and between the machines).

The original has the same beat (derived from the rules cited here, not observed with a 1.3 client). Its answer is the `g_smoothClients` trajectory ("Commands on a bursty path" below:
0x80f56f8 writes the origin as base, the velocity as delta, the player state's `commandTime` as start and 50 ms as
duration, and the client evaluates it at the snapshot's time, MP 0x4cd8d0), which would move the player on by exactly
the missing time. But the 1.3 client's command time is one snapshot interval + 5 ms + the round trip behind the
server's time (MP 0x402d70 sets the client time that far back, and the commands carry it), more than the 50 ms the
trajectory lasts, so every player is moved on by the full 50 ms and the spread stays. With `cl_maxpackets 30` on an
internet server the original's commands also arrive in packets 33 ms or more apart ("Command redundancy" below), so
the spread there is one packet interval, not one frame.

openiw2 (src/netgame/eventrack.h, `EvenTrack`; no 1.3 counterpart): the server keeps each network client's last
positions with their command times and puts into the snapshots (the player's entity as the other clients get it) the
place he had at `snapshot time - lag`, taken between the two commands around that time. `lag` is the largest
`snapshot time - last command time` of the snapshot times of the last 3 s, or the smallest one of them plus his mean command
interval if that is more (the distance swings by one command as the two rates beat, also when the window has seen only
one end of the swing), at most 35 ms above the smallest (one command of a client at 30 frames a second; a path with
larger late stretches is the business of the command hold below, and every ms of lag is a ms the others see him
later); it rises at once and falls by 1 ms per 50 ms of snapshot time. "The smallest" leaves out the lowest twentieth
of the window's distances, and a game frame the server makes up late (after a stall of its own process: it reads every
command that came meanwhile and only then runs the missed frames) measures its distance from the snapshot time plus
the frame's lateness against the server's schedule (`ServerGame::frameLate`). Both are against a busy server host:
before them one short distance (commands read up to the real time, a snapshot time 20 to 70 ms behind it, the newest
command apparently ahead of the snapshot) held the lag under his usual distance for the whole 3 s window, and the
snapshots carried his newest place (traced in the server). Measured with tests/test_mplag.cpp profile `loopback`, the
server process stopped for 20 to 80 ms every 0.2 to 1 s and nothing left out (`IW2_LAG_SETTLE=0`), the share of the
walking client's 50 ms steps in the other client's snapshots more than 6 % off the median: 10 to 36 % before
(4 runs), 3 to 14 % with these two changes (6 runs), 7 to 30 % with only the arrival time of "Commands on a bursty path"
(9 runs), 0 with all three (3 runs). `TODO(spec)`: what was left with these two alone is taken to be the command hold
that the stops started (holds were seen in such runs), not shown separately.
So the other clients get his walk sampled every 50 ms of his own command
time, whatever arrived when. Nothing is drawn ahead of his commands: the place is one he was at, at most `lag` minus
the present distance earlier (4 ms on average for the 120 frames a second above, never over 35 ms). When his newest
command is older than `snapshot time - lag` (a packet later than everything in the window) the snapshot carries his
newest place as before. The positions are forgotten when his movement starts again (a spawn, a place set by a script
or a turret, a command time that went back), and a player the frame itself moved after his commands is sent where he is. Not changed: his own player
state in his own snapshot (his prediction starts from it), his view angles, velocity and events, the server's own
collision, and bots (they move in the frame).
The antilag archive and the killcam ("Antilag", docs/spec/mp-hud.md) keep the same place for that frame, so a shot is
tested against the players where the shooter's snapshots had them (a listen server, whose front end steps the world,
archives the frame before the places are taken and keeps the players' own origins there). `IW2_PLAYER_PLAIN=1` in the server's environment
sends the place after the last command, as before.
Measured the same way, the server run with and without it in turn (the sub-millisecond fraction of "Client time" in
both): where the commands beat (5 or 7 in a third of the snapshots) 19 % in one frame of twenty and 24 % in one of a
hundred without it, 12 % and 13 % with it; between two machines 10 % and 16 % without, 3 to 4 % and 11 % with it. What
is left is taken to be the client clock's steps of 1 ms per snapshot (12 % of one 8.33 ms frame; "Client time"; not
separated in the measurement), which the original has as well.
Tests: tests/test_eventrack.cpp (a walk at a constant speed whose commands arrive 5, 6 or 7 per snapshot: the
snapshot places are 50 ms of the walk apart within 0.01 units, against 42 to 51 ms without it; a late packet holds the
newest place and the lag then falls by 1 ms per snapshot; a restart forgets the track; command times that start again
earlier; stalls of the server every 500 ms with and without the lateness; one short distance) and tests/test_mplag.cpp
profile `loopback` (two clients and a real server: the places of the walking client in the other client's snapshots;
fails with `IW2_PLAYER_PLAIN=1`; each 50 ms step is judged against the steps around it in the same leg, since the
ground changes his pace along a leg, and the second after a stall of the machine is left out).

### Prediction and interpolation

The client's prediction (VA 0x4deae0 in the patch 1.3 MP executable, the cgame's predict routine) runs every frame
unless the player state's movement flag 0x400000 (following) is set or the no-predict dvars are on:
- It starts from a copy of the whole player state of the current snapshot (0x9aa dwords) and runs, through the shared
  movement code, every command of the last 128 whose time lies after that state's `commandTime` and not after the
  newest command. Since the start is the snapshot again on every frame, the same commands give the same states.
- At the command whose time equals the previous frame's predicted `commandTime` it compares the new origin with the
  previous frame's. A difference longer than 0.1 units is a correction: the previous correction is scaled by
  `(cg_errorDecay - (now - errorTime)) / cg_errorDecay` (at least 0; zeroed when cg_errorDecay is 0), the difference
  (old minus new) is added and the time noted. The drawn origin adds the correction scaled the same way, so it fades
  out over cg_errorDecay ms. The dvar's default is 100 (float, registered at 0x4be868 in the patch 1.3 MP executable).
- Respawn reset. When the snapshot transition (0x4df9da..0x4dfafc) takes a new snapshot whose player state is not a
  followed one (movement flags 0xc00000 clear) and whose clientNum (ps+204) or spawn count (stats[5], ps+320) differs from
  the old snapshot's, or a map_restart has set the cgame's restart flag (0x4d0f8b), it copies the new player state over
  the old and runs the respawn reset 0x4e0190. That routine clears the flag, makes the predicted state the snapshot's,
  zeroes the prediction error (0x4e0292..0x4e029c) and other per-life cgame state (the damage kicks, among others). So
  the first frame after a respawn, after the intermission spawn (the gametype scripts spawn the client at the
  intermission spot, which counts a spawn) and after a killcam (the clientNum comes back) draws the new place at once
  instead of decaying the jump away. The step smoothing (0x1516550 / 0x1516554, set by the step event at 0x4e0e98) is
  not part of that reset. A following player state instead zeroes the error when the followed client's entity was
  not in the old snapshot or its teleport bit (eFlags 2) toggled (0x4dfa65..0x4dfaa8). A toggle of the own player
  state's teleport bit alone (getting off a turret) does not run this reset.
  openiw2: `Predictor::predict` resets itself (keeping cg_errorDecay) when clientNum or the spawn count of the server's
  state differs from the last frame's (tests/test_mpperclient.cpp `respawnReset`). What openiw2's predicted state
  keeps beside the wire fields (the count of landings that drives the view's landing dip; the time of the last jump is
  a wire field, jumpStartTime, see "Jump state from the snapshot" below) starts again with it, also at a spawn in place of a client that was playing (a round start of sd, a level restart),
  and the fresh state settles on the spawn's ground in its first commands; that is neither a jump nor the landing of
  one (`respawnCounters` in the same test; the network soak, tests/test_mpnetsoak.cpp, counts neither for 300 ms after
  a spawn and expects no landing of a jump that a spawn ended in the air). A spawn seen from the frame of a jump press
  on for 300 ms cuts that press: the server runs the press's commands after the spawn from the cleared player state
  (ClientSpawn clears it whole, docs/spec/mp.md "Client spawn and the killcam": no jump flag 0x80000, pm_time 0, so a
  jump in the landing slowdown becomes a full one), while the prediction starts afresh in that frame and its jump falls
  into the 300 ms. The frame of the press counts too. The soak once kept the press time as a float of the frame time;
  when the float lay above it, a spawn seen in the press's own frame was taken as one before the press, and the life
  was judged: event.jump with the third apex 39 instead of about 20, two predicted jump starts and three landings
  (seen once on mp_carentan hq, whose match start spawns every player again near the third press, hq.gsc:2043-2066).
  The press time is now the frame time itself (`spawnJudgingOk` in that test replays the case).
- Jump state from the snapshot. Since the start is a copy of the whole player state, the predicted jump state is the
  server's: pm_flags (+12) with the jump bit 0x80000, the landing-slowdown bit 0x200 and the push bit 0x400, pm_time
  (+16, the one timer of all three), jumpStartTime (+112) and the jump's start height (+116). In the 1.3 dedicated server
  the jump start (0x80dca40) stores the command's serverTime in +0x70 (0x80dcac4), the origin z in +0x74, sets 0x80000
  and zeroes pm_time; the gates read +0x70 against the command time (the next jump at least 500 ms later, 0x80dccbc;
  the ladder grab and its animation at least 300 ms, 0x80e58e9 / 0x80e81fd; a float query on a ladder that the game
  module calls, 0x80e9528, gives 0 within 500 ms, 0x80e953e). The landing timer (0x80dc818)
  and the friction (0x80dc925) read 0x80000 with pm_time; the timer countdown clears 0x80000 | 0x200 | 0x400 when pm_time
  runs out (0x80e695a). 0x400 with pm_time = clamp(2 · knockback, 50, 200) comes from a damage push when no timer runs
  (G_Damage, 0x80fb4a9..0x80fb518). The MP ClientSpawn (0x80f910e) clears the player state and sets only pm_flags
  0x1000 (0x80f93f9): no jump bit, pm_time 0, jumpStartTime 0 (the SP spawn's 0x400 with pm_time 100, 0x4e925b, has no
  MP counterpart; openiw2's bots start each life the same way, without it: `World::mpBotFrame` clears their player state
  and does not call `markSpawned`, test mpbotspawnstate). Going prone starts the timer as well (docs/spec/pmove.md "Stance requests").
  openiw2: the server's snapshot fills these five fields from its movement state of the acknowledged command
  (`WorldGame::snapshot`); while a spawn has not yet reached its movement (the spawn count changed, no command run since)
  it sends them as the spawn leaves them (all 0). `Predictor::predict` (through `predictPlayer`) puts them over the
  state it carries, also on a map turret, before it runs the commands. openiw2 keeps the jump time on the movement's own
  step clock (`PlayerState::lastJumpMs`, the sum of the run command lengths), so the wire value is converted at
  commandTime: jumpStartTime = commandTime − (stepClock − lastJumpMs) on the server and the reverse on the client; 0
  stands for no jump in this life both ways (the step clock's own value for it is "long ago", which the gates treat as the
  original treats 0 at any server time from 500 ms on). Before, the client kept its own copy of this state, which after a
  spawn, a map change or a server-only push (knockback) could disagree with the server's for a whole jump or slowdown.
  Tests: tests/test_mpjumpstate.cpp.
- After the run the player-state events are compared with the previous frame's predicted state (0x4e0340): of the
  last four sequence numbers, an event is handled when its number is at or past the previous state's sequence, or
  when it is one of the previous state's last four and its slot holds another event (a changed prediction). So a
  jump event is handled once, not again on each frame that replays the jump command.

The ammunition is part of that predicted state. The copy of the snapshot's whole player state includes the reserve
and loaded-round arrays (in-memory player state +0x118 / +0x318, section 7.3's wire +0x144 / +0x344), and the
replayed commands run the weapon step of the shared movement code, so a shot or a reload of a command the server has
not run yet is already subtracted from (or loaded into) the predicted counters. The HUD reads the counters there:
the ammo / weapon ownerdraws take the current weapon and its loaded rounds from the predicted player state (the
weapon-name ownerdraw SP 0x4a7810 reads the weapon at SP 0xf70998; the low-ammo ownerdraw SP 0x4a7760 reads the
loaded rounds of the weapon's clip slot from the array at SP 0xf70c00, the predicted player state +0x318). So a
snapshot whose state has not seen a predicted shot cannot raise the drawn magazine: the prediction starts from that
snapshot's counters and re-applies the pending commands' weapon step on top, every frame.

### Command steps (server and prediction)

VAs in the 1.3 Linux dedicated server unless marked MP (the patch 1.3 MP executable).
- Order of a server frame: the common frame (0x80626f4) first empties the event queue (0x806182a; a packet goes to
  0x80960e2 and from there, through the netchan, to the command reader of section 4), and only then calls the server
  frame (0x80969b0). A command is run by the game the moment its packet is read, with the level time of the last game
  frame. The server frame adds the elapsed time to a residual and runs one game frame (0x8096752) per whole frame
  length in it (loop 0x8096db7..0x8096deb); between two such frames one routine is called (0x809b016) and after the
  loop two (0x809bcce, then 0x809b016 again); none of them is the packet reader. So after a stall every waiting
  command runs against the old level time and the catch-up frames follow. `TODO(spec)`: 0x809b016 is taken to be the
  snapshot archive (it calls the player-state writer 0x806a200 for every client) and 0x809bcce the sending of the
  client messages; both are named by what they call, not read in full.
- The time a common frame hands to the server frame is capped (0x8062594, called at 0x80627b4; MP 0x434cb0, called
  from the common frame at MP 0x43502a): the milliseconds since the last common frame, at least 1, at most 5000 on a
  dedicated server (the `dedicated` dvar set, MP 0xc22f00; a frame over 500 ms and under 500000 ms first prints
  `Hitch warning: %i msec frame time`), else at most 200 while `sv_running` (MP 0xc26108) is set (a listen server: the
  game runs its own server) and 5000 while it is not. The MP executable's common frame hands the same capped value to
  the server frame (MP 0x45c550: it tests `sv_running` and is where the server is ended with `EXE_SERVERKILLED`) and,
  when not dedicated, to the client frame (MP 0x40f770: it scales its time by the timescale factor the cap routine
  stores at MP 0xc2610c and runs the client's own work such as a silent screenshot; `TODO(spec)`: both named by
  what they touch, not read in full). After a frame longer
  than the cap (a map load, a stall of the machine) the server frame runs at most the cap's worth of missed game
  frames (100 at 20 a second on a dedicated server, 4 on a listen server); the rest of the time is not made up, so
  the level time stays behind the real time by it. (The same routine first applies `fixedtime` or the `timescale`
  dvars; not modelled.)
  openiw2: `net::frameMsecCap` (src/net/server.h) gives the cap, `Server::maxFrameMsec` holds it (the dedicated server
  5000 with `hitchWarning`, iw2view's listen server 200, the same 200 ms its host world steps with at most,
  src/game/framescale.h). The time jump of "Client time" (a server behind its frame schedule by more than 500 ms) is
  judged before the cap moves the schedule, so a listen host's frame of 500 ms or more is still a jump although the
  cap leaves the schedule only 200 ms behind. Before, every missed frame was made up at once. Seen then: after a map change that took
  40 s on a busy machine both clients of the network soak were dropped with `EXE_SERVERCOMMANDOVERFLOW` as soon as
  they had the new level (5 runs of 5); that the burst of made-up frames caused it is inferred, not shown. The long
  map change itself is taken to be the bots' navigation graph generated again: tests/test_mpbots.cpp removed the
  shared cached mp_toujane graphs while the soak ran (reproduced once with a parallel test pass: the soak server's mp_toujane sd load took 13 s, its
  `Hitch warning` line; the test now caches into a folder of its own, and a generated graph prints a line with its
  time).
- The game's client think (0x80f5d2e) clamps the command's time to level time - 1000 .. + 200 (0x80f5d54..0x80f5d92)
  and takes the difference to the player state's `commandTime`. A difference below 1 ms ends the routine at once
  (0x80f5da6..0x80f5dcb, unless the client follows another one): nothing of that command runs, neither the movement
  nor the weapon, and no button of it is seen. The difference clamped to 200 ms (0x80f5dd0) is not the movement step:
  the movement routine below takes its time from the command and `commandTime` itself. `TODO(spec)`: what the clamped
  value is used for (it is converted to seconds at 0x80f6028 for a routine called before the movement).
- The movement routine (0x80e9464, called at 0x80f63de; the same code in the client's prediction, MP 0x51af70) does
  nothing for a command not newer than `commandTime`, moves `commandTime` up to the command's time - 1000 when it is
  further back, and then runs the single step (0x80e8934) in pieces of at most 66 ms until `commandTime` is the
  command's time. After each piece the command becomes the "old command" of the next one, so a button press is an edge
  in the first piece only. The weapon step is part of every piece: the single step calls the weapon routine
  (0x80f066e, the one that tests the weapon states, weapon time ps+0x34 and weapon delay ps+0x38) in each of its
  movement branches (0x80e907b, 0x80e9223, 0x80e933a), so a long command can fire more than once. The single step
  itself clamps a piece to 200 ms (0x80e8ca5), which the 66 ms pieces never reach.
- No time is lost by this: after a stall the commands beyond level time + 200 all carry the same clamped time, the
  first of them runs up to it and the others are skipped, and the next command after the catch-up frames runs the
  whole gap with its own buttons. The client ran those commands one by one, so the two weapon timers can end a shot on
  different commands, and within the gap the number of shots can differ (the server steps 66 ms, the client its
  frames; a shot sets the weapon time to the fire time, SP 0x4ded30, so the cadence follows the step size).
- A consequence of the skip: a press shorter than such a stall (a jump, a single shot) whose commands all fall among the
  skipped ones never reaches the game, although the client ran it in its prediction; the next snapshot takes the
  predicted jump or shot back. openiw2's server does the same (tests/test_mpperclient.cpp: a jump held 48..148 ms past
  the level time jumps, one held 240..340 ms does not), so tests/test_mpnetsoak.cpp does not count presses against the
  prediction for a life in which the server stalled during them.

openiw2 (src/netgame/netmove.cpp): `usercmdMsec` is that difference (50 ms for the first command, at most 1000),
`runUsercmd` moves in pieces of at most 66 ms, and the weapon runs the same pieces (`weaponStep`,
src/netgame/netcombat.cpp), on the server and in the client's prediction alike. The server's client think returns
before anything else for a command whose clamped time is not newer than the last one run; one older than it (only the
clock-reset exception of "Client time" lets such a command through) becomes the last command time and runs nothing.
The local game (no commands) keeps its per-frame weapon step, at most 100 ms.

### Remote sounds, killcam input, spawn (network client)

- Fire sound of a player entity (VA 0x4d70b0 in the patch 1.3 MP executable): the alias starts as the weapon info's
  fireSound (+0xdc). The player variant fireSoundPlayer (+0xe0) replaces it only when the snapshot is a first-person
  one (snapshot flags 0xc00000) and the event's entity is the player state's clientNum (ps +0xd8); the same test picks
  lastShotSoundPlayer (+0xe8) for event 0xa0, otherwise lastShotSound (+0xe4) when set. The local view's sound goes
  through the view-weapon path; any other entity's is started at its flash tag (falling back to the entity's
  position) as a positional sound, and for a player entity the compass ping follows (0x4daed0). The shipped player
  aliases are non-positional ("local" channel, very large minimum distance), so another player's shot must never use
  them. Reload, melee swipe and the throw of another player use the plain fields (reloadSound, meleeSwipeSound,
  fireSound of the offhand) at the shooter's position, as openiw2 does.
- Muzzle flash of another player: the fire event sets the entity's flash flag (0x4d70fa, cent +0x1e2); the weapon draw
  of the player entity plays the weapon's worldFlashEffect on the world model's tag_flash. openiw2 queues that effect
  bolted to the shooter's tag_flash for every non-local player's shot (network client and listen host); the torso
  animation is the player anim script's fireweapon event (docs/spec/mp-players.md).
- Intermission and spectating: pm_type 4 / 5 are in the PM_Weapon early-out (pm_type >= 4) like death, so no fire,
  aim, reload or throw runs and the aim fraction is 0 (no zoom). The client applies the same rule to its predicted
  weapon (`game::weaponInputBlocked`); the server's weapon step already runs only for a playing client.
- Killcam: while the player state is a followed one (pm_flags 0x400000) the cgame predicts nothing (0x4deae0, section
  "Prediction and interpolation"), so the local input steps no weapon: no own shots, effects or sounds. openiw2 runs
  the predicted weapon as dead then; the view weapon and the shots are the followed client's (section 13).
- Spawn: the predicted state restarts from zero at a spawn (pm_type from non-zero to 0), so its event sequence starts
  again at 0. The handled count follows such a drop (more than 4 below it); before, the footsteps and landings of the
  new life stayed silent until the new sequence passed the old count. A held offhand (a cooked or held grenade at the
  death) is dropped by the dead weapon step, so the next life's view weapon is its own weapon. TODO(spec): the VA of
  the server spawn's player state clear.

### View angles

- SetClientViewAngle (0x80f85d8 in the 1.3 Linux dedicated server; callers: ClientSpawn 0x80f940e, which the `spawn`
  method runs for a playing and for an intermission spawn, `setPlayerAngles` 0x80fa964, and the turret and
  further game paths at 0x80ff47e, 0x810a78b, 0x811de41) sets, for each axis, delta_angles (ps+0x54, wire fields
  `delta_angles[0..2]`, 16 bits) to the wanted angle as a 16-bit angle (times 65536 / 360, truncated, & 0xffff) minus
  the angle of the client's last command (client +0x26d4), then the entity's angles and the player state's viewangles
  (ps+0xe8) to the wanted angle. A prone player first gets its yaw limited (0x80f85f1..0x80f8866, TODO(spec)).
- The movement adds delta_angles to every command's angles (16 bits) before it uses them, on the server and in the
  client's prediction alike. The client keeps sending its own accumulated view (cl.viewangles) as the command angles;
  its drawn view is those angles plus the player state's delta, so the view turns to the server's angle at once and
  later mouse input continues from there. openiw2's front end keeps the drawn view in its camera: when the snapshot's
  delta changes, the camera turns by the change, and the command angles sent are the camera minus the delta (the same
  sum). Intermission (pm_type 5) ignores the view input (`viewInputIgnored`), so the view stays at the intermission
  spawn's angles there.
- The place where a command's angles become the view is the move's view-angle routine (MP 0x519340, called by the
  single move at 0x51aa3e; the dedicated server's 0x80e6eb8, called at 0x80e8d41). For pm_type 5 it returns at once
  (0x51934e, 0x80e6eca). For pm_type 6 and above (the dead types) the command's angles do not reach the view angles
  either: the routine only puts the yaw of command plus delta into ps+0x130 while that field holds 999 and hands
  over to MP 0x518ff0 (0x80e69f4), which was not read here. Otherwise each view angle is the command's angle plus
  delta_angles as a signed 16-bit angle times 360 / 65536 (0x51942b..0x519492). The pitch is limited first, to
  -`player_view_pitch_up` .. `player_view_pitch_down` (85 both, each times 65536 / 360 and truncated,
  0x5193b9..0x5193fb): a sum beyond a limit becomes the limit, and delta_angles[0] is set to the limit minus the
  command's pitch (0x519403..0x519429, 0x80e6ffc..0x80e7056), so the limit moves the delta; the client's prediction
  runs the same routine, and its view angles are what the client draws. The routine's rest (from 0x519498, first the
  branch of a turret user, eFlags & 0x300) was not read in this pass.
- The command's angles are more than the view the mouse built. The 1.3 client's command builder (MP 0x408a90, the
  loop at 0x408ad0..0x408af3) sends for each of the three axes the accumulated view angle (0x98fdec..) plus an offset
  the cgame hands over once per frame (0x98fde0.., stored by MP 0x4cbe50 at 0x4cbe90..0x4cbee6), times 65536 / 360
  (0x5c3f0c), truncated to 16 bits. The offset is the sum of two cgame vectors:
  - the view kick of the weapon's recoil (angles 0x151a0bc..c4, angular velocity 0x151a0b0..b8). The fire event of
    the own first-person player (MP 0x4d70b0, at 0x4d7122..0x4d7131) runs the shared recoil routine (MP 0x4f5860):
    four random numbers; a pitch between the weapon's view kick limits (def +0x4a0 / +0x4a4 with the aim fraction at
    1, else +0x4e8 / +0x4ec) and a yaw (+0x4a8 / +0x4ac, else +0x4f0 / +0x4f4), both times the reduced-kick percentage
    (+0x47c aimed, +0x4c4 from the hip) while the reduced-kick time ps+0x40 runs; it adds {-pitch, yaw, -yaw / 2} to
    the velocity. The spring MP 0x4cec80 (steps of 5 ms; centre speed def +0x4b0 with the aim fraction above 0.5,
    else +0x4f8, 2400 without a weapon; every angle kept within 10 degrees) turns the velocity into the angles and
    brings them back to zero. These are the routines of the single player view kick (docs/spec/weapons.md), which
    single player adds to the drawn view instead;
  - the aim view error (0x151a0c8..cc): when the aim overlay of a weapon with `adsViewErrorMax` (def +0x338) other
    than 0 comes up (bit 0x800000 at snapshot +0x18 and the overlay test MP 0x4c8780), once per rise, a vector of a
    random direction and a length between `adsViewErrorMin` (+0x334) and the maximum is added (MP
    0x4defa2..0x4df054). None of the 42 weapon files of the shipped multiplayer game sets the maximum.
  No other code reads the kick angles: the multiplayer view (MP 0x4cf9ef..0x4cfb5a) starts from the predicted player
  state's view angles and adds only the shared view-angle offsets of section 13 (MP 0x4cee10). So the recoil reaches
  the screen, the server's view angles, the other clients' picture of the player and the server's bullets through
  the commands alone, and a followed client's view (spectator, killcam) carries that client's kick in its view
  angles. Both vectors are zeroed with the view state (MP 0x4cffef..0x4d0021) and by the respawn reset (MP
  0x4e0216..0x4e0234).
  openiw2: a network client's command angles are its camera plus the pitch and yaw of its recoil's view kick
  (`netgame::kickedView`, src/netgame/netshot.h; `RecoilKick`), the pitch sum kept within the camera's 89 degrees.
  The 1.3 client puts no limit of its own on the accumulated angle: its keyboard and mouse steps add to it (MP
  0x4081f0, 0x408510; the mouse's pitch at 0x408841..0x40884e) and the command creation (MP 0x408b00) only keeps the
  pitch change of one frame within 90 degrees (0x408b49..0x408b8c). The limit is the move's, in the view-angle
  routine above, so there a kick that takes the sum past 85 degrees moves the delta for good and the view ends that
  much short of the limit when the kick has gone. TODO(spec): [stays: older than the kick in the commands, the same
  on both sides] openiw2's move does not apply that limit (its camera stops at 89 degrees and the move takes the
  command's pitch as it comes), on the server and in the prediction alike, so both still fire along one line when a
  kick takes the pitch past 85, and the view comes back to the camera's pitch. The view a network client draws adds
  the kick its last command carried, not the one the frame's recoil step has made of it since, so the picture is the
  view the server has and the line the next shot leaves along (section 13 "Shot direction and spread"). The 1.3
  client gets the same from its order: the frame routine MP 0x434f70 runs the client frame that creates the command
  at 0x43506a and only then, at 0x43509f, the screen update that runs the cgame (whose one call of MP 0x4cbe50 is at
  0x4d0150), so a frame's command and its picture both hold the offset the frame before stored. The kick's roll and
  the aim view error are not sent.

### Predicted weapon

In the original the weapon is part of the predicted player state: every frame starts from the snapshot's copy
(weapon time ps+52, weapon delay ps+56, weapon state ps+216, the counters, the event ring ps+164..) and the replayed
commands run the weapon step, measured from the snapshot's `commandTime`, which need not be the time of any command
the client sent (the clamp). A shot is an event of the ring (fire 0x9e, last shot 0xa0); the event check (MP 0x4e0340)
plays an event when its sequence number is new against the previous frame's predicted state or its slot changed. So
- a shot the client predicted on another command than the server takes the same sequence number and is not played
  twice;
- a shot the server fired and the client did not predict arrives in the snapshot's ring with a new number and is played
  from there;
- the drawn counters are always the snapshot's plus the weapon steps of the commands after it.
A prediction can still be ahead of the server (more shots in a gap than the server's 66 ms pieces fired): the events
were played, and the next snapshot takes the rounds back.

openiw2 (src/netgame/netmove.cpp `Predictor`, `PredictedAmmo`; src/netgame/netcombat.cpp `PredictedWeapon`): the wire
player state carries only part of the movement and weapon state (commandTime, pm_type, origin, velocity, bob cycle,
weapon time and state, the counters, the event ring of the client's own weapon events; see section 7.3). The rest
comes from this client's own result for the newest command at or before the snapshot's `commandTime`, kept per command
time; the server's fields are put over it and the newer commands are run, the first one from the snapshot's
`commandTime`.
- Movement: every frame, as described above. Outside jumps the predicted origin of an acknowledged command equals
  the server's (measured by the network soak: 0.00 units). Two things the client cannot predict: the push of a hit
  (the server adds the knockback to the velocity before the client's next command; about 2 units until the snapshot
  brings the velocity) and a placement by the server (a spawn toggles the teleport bit, a map_restart flips the
  snapshot flag 4 of section 11).
- Weapon: the weapon simulation is a deterministic function of the state and the commands, so the client steps it once
  per command and keeps the weapon after every command together with the command's weapon input and its shots. A new
  snapshot is compared with the kept weapon of its `commandTime`: same weapon, same state, weapon time within 2 ms.
  When they agree nothing is done (a replay would give the same result). When they differ, or no command has that time,
  the weapon is rebuilt: the kept weapon gets the server's state and time (`PlayerWeapon::applyServer`: the same state
  takes the time; between ready, firing, rechambering and reloading the state is entered as the server has it; other
  differences, a weapon change or an offhand throw under way, are left to a later snapshot), the inventory gets the
  snapshot's counters, and the kept commands after `commandTime` are run again with their kept inputs. Sounds and
  script-visible events of the replay are dropped (they were played when the commands first ran); those of entering
  the server's state are played.
- Counters: `PredictedAmmo` keeps what each command's weapon step changed; a snapshot's counters are drawn with the
  changes of the commands after its `commandTime`. A rebuild replaces those changes by the replay's.
- Shots: the client counts fire events, not weapon steps. The predicted number is the server's (the fire events seen
  in the snapshots' ring, by sequence number) plus the shots of the kept commands after the snapshot's `commandTime`.
  A shot is played (flash, sound, kick, the soak's shot count) when that number passes the highest value played so far.
  This differs from 0x4e0340 in one point, on purpose: the comparison is with the highest number played, not with the
  previous frame's state, so a prediction that falls back after a correction and reaches the same number again does
  not play the shot a second time. A played number the prediction has fallen below stands for the server's next shot
  for 1000 ms of command time (the longest time one command runs); after that it is given back and the next shot is
  played again, so a shot predicted in a stall that the server never fires costs no later shot its sound and flash.
  With the comparison against the previous frame alone the model of tests/test_weaponpredict.cpp plays shots twice
  in 20 to 376 of 450 stalled magazine runs, depending on the weapon; with this rule in none. The ring holds four events; when a snapshot's sequence number is more than four
  past the previous one (a long command after a stall fires once per piece), the events that left the ring count as
  fire events as far as the snapshot's loaded rounds of the weapon fell by more than the fire events still in the
  ring. (The original loses such events.)
- The weapon step of a command is skipped when its time is not newer than the last stepped one (the server skips the
  command as well). On a map turret neither side runs the weapon; the command's time is passed, so the first
  step after it is that command's own.
- Aim spread: the movement's part of the aim spread scale (decay, turning, moving, the jump) is replayed with the
  commands. The weapon step's part (a weapon coming up, crawling and melee, the shots; section 13 "Shot direction
  and spread") is made by the front end once per command, and the scale the command ended on is kept per command
  time (`Predictor::noteAimSpread`), so a replay of that command ends on the same scale and the next command's shot
  starts from the scale the server has. The 1.3 player state carries the scale (`aimSpread`, ps+0x5d4); openiw2's
  server does not send it in a client's own player state, so the prediction's scale is its own: both sides run the
  same steps, and after a wrong prediction the decay brings them together within a fraction of a second.

### Predicted turret fire

The 1.3 client does not predict a map turret: the server fires it in its game frame (the fire timer drops by 50
every frame and, with attack held, a timer below 1 restarts at fireTime and shoots; docs/spec/turrets.md
"Multiplayer"), and the client shows the shot when the turret's event arrives (MP 0x4d7143: the flash of the own
turret). So the own turret's first shot comes a round trip, up to a game frame and the client's event delay after
the press. (openiw2's command hold on a bursty path, section 10 "Commands on a bursty path", added up to 100 ms to
that until the commands with an action were taken out of it.)
Measured with tests/test_mplag.cpp's turret mode on an idle machine (attack press to the first snapshot with the
shot, one 2 s burst every 6 s for 60 s): wifi 34..82 ms, wifiburst 46..102 ms, wan 93..140 ms, spike (2..4 ms each
way, 85 ms dark every 500 ms) 92..140 ms while the hold kept the attack command back (the server's trace showed it
engaged for those presses; 97..151 ms with `IW2_CMD_ACTION=-1` on a busy machine) and 16..115 ms since, 41 to 49 ms
at the median of four runs (the large ones are presses made in a dark stretch); radio (220 ms dark) 116..357 ms,
measured with the hold. openiw2 rule (`PredictedTurret`, src/netgame/predictedturret.h; `RemoteView::predictTurret`): while
the player state says the client is on a turret (the 0x300 eFlags bits and viewLockEntity), every command runs the
server's rule on the command's own time: the first command with attack after the timer ran out shoots at once, and
while attack is held the shots follow every 50 · ceil(fireTime / 50) ms (the server's interval), a long command
getting the shots of the frames it spans (at most four, the ring's size); a release keeps the timer, so a new press
before it ran out waits. Each predicted shot is played at once as the turret's shot (flash, view shake, impact trace)
and the fire loop (the weapon's loopFireSound, docs/spec/turrets.md "Multiplayer") runs until fireTime · 3 after the last predicted shot, then
stopFireSound plays. The server's shot events of that turret (section 11, drawn pair) stand for the predicted
shots first and are not played again; one more than predicted is played; a predicted shot the server has not
matched within 1000 ms of command time is given up. The bullets, their damage and the turret's aim for the other
players stay the server's.
The own gun's aim on the client is the frame's view, not its entity state: the 1.3 cgame aims the turret the player
state is locked to by the view angles minus the turret's angles (MP 0x4cc40f..0x4cc443) and every other turret by its
entity state's angles2, so the gun, its tag_flash and the start of its tracers (0x4d7930) turn with the view at once.
The entity state's aim is the view of a round trip and a game frame ago, with a command hold up to 100 ms older
still (while the gunner does not fire: a command with attack is not held): in a fast turn (320 degrees a second)
that is 16 degrees per game frame of delay. openiw2
(`World::mpAimRemoteTurret`, called by `RemoteView::predictTurret` with the view of the frame's command): the client's
copy of its own turret takes that aim in every frame and keeps it until the next one; the snapshots do not put the
entity state's aim back while the client is on that gun (`World::mpRemoteTurretAimed`). So a predicted shot is traced
along the view of its command (the server's turret think aims the gun by the last command it has run when its frame
fires), a server shot no prediction stood for along the client's last frame's view, and the tracers leave the muzzle
as it is drawn. (Before, both were traced along the entity state's aim: tracers at an angle to the gun in a fast turn,
wider with more delay.)
The other clients' guns keep the entity state's aim; their tracers run from the gun's tag_flash to the server's
impact point, whatever the aim. The own first-person rifle or submachine gun draws no tracer (0x4d7a50 skips the
first-person client).
Tests: tests/test_predictedturret.cpp (the rule), tests/test_mpturretview.cpp (a press
before its snapshot flashes and starts the loop in that frame; every server shot is drawn once; firing in a sweep of
16 degrees per game frame, every predicted shot and its tracer within the spread of the command's view, 0.45
degrees, where the snapshot's aim is 16 degrees behind; a server shot without a prediction within 0.4 degrees of the
client's last aim where the snapshot's is 32 degrees off; a watching client's tracers within 0.5 degrees of the
gunner's view).

### Weapon selection

The weapon a client asks for (the weapon byte of its commands) is the cgame's selected weapon (MP client 0x1519ed0,
with the time of the last change at 0x1519ed4). In the 1.3 client it changes only in these places:
- the player's own input (weapon keys, next / previous weapon, the out-of-ammo switch) through the select routine
  0x4d7df0, which stores the new index and the current time, touches the weapon-info fade and, unless the new weapon is
  the current weapon's alternate, ends a toggled aim;
- the reliable server command `a <index>` (letter 0x61 of the server-command switch 0x4d1bb8, case 0x4d1bd5): the
  index is read with atoi and passed to the same select routine;
- a respawn of the predicted player state (0x4e0190, called from the snapshot transition at 0x4df398 and 0x4dfafc
  when the client number or a spawn marker of the player state changes, or after a map restart flag): the selection
  is set to the player state's weapon (ps+0xd4);
- a selection outside the weapon table is cleared to 0 (0x4d014a), and a selected weapon the player no longer owns is
  cleared before the next one is chosen (0x4d6f39).
The snapshot's weapon is never compared with the selection otherwise: a snapshot that still shows the previous weapon
(the server has not yet run the commands that ask for the new one, or is still lowering the old one) does not touch it.

On the server, a script that changes the weapon outside the client's commands tells the client by that command. The
`switchToWeapon` method (1.3 Linux dedicated server 0x80fa1b6) checks that the player owns the weapon and calls the
sender 0x8120e0a, which queues `a <index>` as a reliable command for that client (format "%c %i" with 0x61); two
further game paths call the same sender (0x80feb98 and 0x81056b5, an item pickup and a weapon exchange; TODO(spec):
which pickup cases). `switchToOffhand` uses a sibling sender with the letter 0x43. `setSpawnWeapon` (0x80faf9a) only
writes the player state's weapon (and weapon state 0) and sends nothing: the client takes it at the respawn.

openiw2: the server's weapon step (src/netgame/netcombat.cpp) sees a script's change as a `$weapon` that differs from
the one it wrote; for a playing client it then queues `a <index>` (index in the weapon list configstring, as the
command's weapon byte). The client (src/netgame/weaponselect.h `NetWeaponSelection`) takes a selection from that
command, from the player state's weapon at a spawn (pm_type changing to 0 from another value, a new gamestate, or no
selection yet) and when the selected weapon is no longer owned; it ignores the snapshot's weapon otherwise. Before,
the client took every snapshot weapon that differed from the one it had drawn as a script's change, held off for 2 s
after its own change but only until a snapshot first showed the selection. With changes in quick succession (a wheel
turned twice, a key pressed again before the first change reached the server) the server, which lowers and raises in
its own time, later still showed an older weapon; the client selected it again, its commands asked the server for it,
and the two sides chased each other's stale state. tests/test_mplag.cpp (ctest `mplag_weapon`: the `wan` path with the
rate limits of a remote client, a change every 150 ms) counts selection changes without a press: 0 with this rule;
the earlier rule (IW2_LAG_OLDSELECT=1) gives several per run at 150 and 400 ms between presses.

### Client clock after a gamestate

A gamestate (connect, a new map, map_restart) starts the server's time again. The client then clears its clock
(delta, floor), its last command time and the command history its packets and prediction use, as the original's
cleared client state does: commands before the level's first snapshot carry time 0,
and the first snapshot sets the clock. openiw2 kept the old level's command time once, so every command of the new
level went out as "previous + 1 ms" and the server ran the player in slow motion (slow walk, slow falls, weapon
timers lagging the client's).

### Map change

When the server loads another map (map rotation, `map`, a restart that is not a fast restart) it sends every connected
client a new gamestate, as on connect: every client goes back to connected, and its next packet (still carrying the old
server id) gets the gamestate by the rule of section 4; a client that is dead, spectating or loading is treated the
same way, since only the server id and the acknowledgement count. (iw2view's listen server notices the new level by a
level counter, not by the World's address, which a new level may reuse.) The client drops the level it has and loads the map named by the new
server info (`mapname`), then goes on with the snapshots of the new map; the team and weapon menus come again from the
gametype's connect. Implemented: iw2view counts the gamestates (`GameClient::gamestates`) and starts the level load for
each one newer than the one its level was built from that carries another server id (a gamestate sent again
  while the client was still loading is not a new map). This relies on the server rule of section 4 that a map load never
  keeps the previous id. TODO(spec): the client's state machine during that load (the
exe's client states 5..7) is not modelled; snapshots arriving meanwhile are applied to the new world.
Tested end to end by tests/test_mpmapchange.cpp (ctest `mpmapchange_e2e`): two network clients and 50 bots on
mp_toujane dm, the console's `map mp_carentan`; both clients stay connected, get the new gamestate, join through the
menus again and spawn at mp_carentan's deathmatch spawn points (also with the bots' graph generated during the load).

## 11. Network game content

Sources: VAs in the 1.3 Linux dedicated server (`0x8…`); "observed" means seen in the decoded gamestate and snapshots
of that server on mp_toujane dm with the differential test of section 9.

`src/netgame/worldgame.cpp` is the game behind the server core for both `tools/iw2server` and the listen server in
iw2view (the host's own player stays MP client 0; the host's front end runs the world's frames). The gamestate tells
each client its MP client number, so entity and client-state numbers are MP client numbers for players.
`src/netgame/remoteview.cpp` applies the snapshots to the client's remote World; the remote world keeps the local
view in slot 0, so the server's client 0 takes the local client's number there.

### Configstrings of the 1.3 gamestate

The game keeps its name tables with one search-or-add routine (0x811d300; it fails with "G_FindConfigstringIndex:
overflow", a dropping error with the text `G_FindConfigstringIndex: overflow (<base>): '<name>'`) that takes the first configstring, the table size and whether to add a missing name. Index 0 means
"none", so name i of a table is configstring base + i. The bases at the call sites:

| table | base | size | call site |
|---|---|---|---|
| models | 334 | 256 | model index routine (G_ModelIndex error text; the lookup reads 334 + i at 0x811d5bd) |
| sounds | 590 | 256 | 0x811d694 |
| effects (loadfx) | 846 | 64 | 0x811d62d |
| (a table of 256 at 910) | 910 | 256 | 0x8115442, `TODO(spec)` |
| shell shocks | 1166 | 16 | 0x811d660, 0x80fd701 |
| localized strings | 1310 | 256 | 0x811d43c |
| materials (shaders) | 1566 | 128 | 0x811d494 |
| (a table of 32 at 110) | 110 | 32 | 0x811d5f8, `TODO(spec)` |

When the table is full and the name is new, the routine prints the error and the server session ends (error type 1). openiw2
(`ConfigstringRange`) reports the same text once per name on stderr, keeps running, and sends nothing for the name (index
-1). Entities: the spawn routine (0x811e9d6) takes the next free slot, and when all 1022 are used (0x3fe) it lists the
entities and raises "G_Spawn: no free entities" (0x811ea04); openiw2 reports that text once per level on stderr when
`WorldGame` has no wire number left, and the object gets no entity on the wire.

Fixed configstrings set by the server (SV_SetConfigstring, 0x8092780; constant first argument at the call sites):
0 server info and 1 system info (0x8096d3b, 0x8096d6d; keys in the order observed: server info `g_antilag g_gametype
gamename mapname protocol scr_friendlyfire scr_killcam shortversion sv_allowAnonymous sv_floodProtect sv_hostname
sv_maxclients sv_maxPing sv_maxRate sv_minPing sv_privateClients sv_punkbuster sv_pure sv_voice`; system info
`bg_fallDamageMaxHeight bg_fallDamageMinHeight g_synchronousClients sv_cheats sv_disableClientConsole sv_pure
sv_referencedIwdNames sv_referencedIwds sv_serverid sv_voice sv_voiceQuality timescale`), 2 (0x811b5c5), 3 (ambient
sound, 0x8114b0d), 4..6 (0x811b674, 0x80f68e9, 0x80f690e), 7 (the weapon list, 0x8106f75), 8 (0x810710d), 11..22
(0x811b6ff, 0x80fe4d0, 0x811b5ea, 0x811b68c, 0x81008c9.., 0x8109356 and others), and the menus
from 1246 (section 10). Observed contents: 7 is every registered weapon name separated by single spaces, the default
weapon first, then the turret weapons of the map, then the items in precache order; a weapon number on the wire
(player state current / offhand weapon, owned-weapon bits, ammo and clip slots, entity weapon, user command weapon
byte) is the 1-based position in that list. Status icons (precacheStatusIcon) were observed at 23 and 24, the map's
models in the order of the map's entity list (misc_model included) after model 1 `xmodel/defaultweapon`, then the
script's precacheModel calls with each precached item's world and projectile models at the time of the item's
precache. 15..18 are the vote's time, display text, yes count and no count (written at 0x81008c9..0x8100927 by the
`callvote` client command, docs/spec/mp-vote.md "Configstrings and the player-state bit"); openiw2 sends them as they
change and puts the non-empty ones into a new client's gamestate.

Further fixed and table configstrings (openiw2 produces all of them):
- 2..4, 11, 13 from the map's worldspawn (SP_worldspawn 0x811b56a): 2 the constant `cod`, 3 `n\<ambienttrack>`,
  4 the `message` key, 11 `northyaw` (default `0`), 13 the server time of the level's start (observed `0` on a new
  map and the time of the round restart in sd; openiw2 sends the time of its last map_restart).
- 3 is replaced by ambientPlay (`n\<alias>\t\<level time + fade ms>`) and ambientStop (`t\<time>`); 12 is the
  fog of setExpFog / setCullFog (`<near> <far> <density> <r> <g> <b> <ms>`, observed `0 1 0.00015 0.9 0.95 1 0`).
- 8: the registered weapon numbers 0..n as a bit mask in 33 hex digits, the low four bits first (observed
  `fffff3…` for 21 weapons; set right after the weapon list, 0x810710d).
- 22: `\winner\0` (observed; set at 0x8109356, `TODO(spec)`: later values).
- 31..: head icons (precacheHeadIcon, base 30) in precache order (observed: `talkingicon` at 31 in dm, after two
  team icons at 33 in tdm and sd).
- 142..237 dvar names and 238..333 their values (empty values have no configstring): the engine's synced dvars
  (bg_*, friction, inertia*, jump_*, mantle_*, player_*, stopspeed, with their 1.3 defaults), the team banner, colour
  and name dvars and the cvars of makeCvarServerInfo (0x8116bfa), sorted by name ignoring case. Colour dvars print
  each component as byte / 255 with four components (".25 .25 .75" becomes `0.25098 0.25098 0.74902 0`).
- Sounds (base 590): a registered weapon's loop / stop fire sounds (observed for the turret: 591..594). Sounds the
  scripts play at run time are registered then on the 1.3 server (observed 595.. in sd: announcer and voice
  aliases); openiw2 registers every alias the scripts play when it is first played.
- Hint strings (base 1278, index 0 used): a registered weapon's use / drop hint strings, then the texts of
  setHintString (observed `PLATFORM_HOLD_TO_PLANT_EXPLOSIVES` at 1280 in sd).
- Material names are stored in lower case (observed `objectivea` for `objectiveA`).
Names the scripts register later in the game reach the clients as `d <index> <text>` commands.

### Entities

- Numbers: 0..63 clients; a map entity has 71 + its position in the map's entity list (worldspawn 0; observed for
  turrets, script models and the first script brush model: 84, 308, 311, 368, 472, 517). 64..71 are not map entities
  (`TODO(spec)`: what holds them). openiw2 gives entities spawned later the lowest number from 72 that no map entity
  of the world (living or deleted), wire entity or event holds, as for the event entities below: the numbers of
  map-list entries the game never spawns (misc_model, light, info_null) are free. Numbering after the whole list left
  no number on mp_carentan (over 1800 entries), so dropped weapons and grenades were not sent there.
  `TODO(spec)`: the server's free-slot delay.
- Players: entity number = client number, eType 1, clientNum (+0x90) the client, pos.trType 3 with pos.trDuration 50 and the velocity in
  pos.trDelta (section 10 "Commands on a bursty path": pos.trTime is the player state's `commandTime`), apos.trType 1, solid 0x66010f (the packed box: 15 sideways, 1 down, 70 up),
  groundEntityNum 1022 on the ground, the weapon number, the event ring; eFlags as listed below. legsAnim / torsoAnim are
  the player state's animations (0x80dfe37..0x80dfe4c): an entry of the multiplayer tree's animation table with the
  toggle bit 0x200 (docs/spec/mp-players.md "Animation numbers on the wire"; openiw2 uses its own tree node numbers,
  `TODO(spec)`: the 1.3 entry order). openiw2 sends in legsAnim only what the
  client cannot derive from the rest of the entity state: a climb or mantle animation and the jump and landing
  animations with their hold in the air (docs/spec/mp-players.md "Ladder and mantle move types", "Jumps and
  landings"), 0 otherwise. openiw2 sends the
  snapshot time as pos.trTime, so the trajectory evaluates to the origin and a player is drawn at his origin, where
  the server's hit tests have him, without the original's 50 ms lead (`TODO(spec)`: whether the 1.3 antilag positions
  include that lead).
- Client state: name, team (+4: 0 none, as in dm, 3 spectator; 1 axis / 2 allies by openiw2's coding,
  `TODO(spec)`), body model index (+8) and the attached models in attach order (+12..: head, helmet).
- Script models: eType 6 with the model index in typeIndex (0 for a script model without a model); brush models:
  typeIndex the inline model number and solid 0xffffff, eType 6 for script brush models and eType 0 with eFlags 1
  for other triggers (observed for trigger_hurt); a brush entity outside the world's bounds is not sent (observed for the sd bomb trigger, which the map places
  outside the playable area; `TODO(spec)`: the linking rule). Turrets: eType 9, the model in typeIndex and the turret weapon number in weapon
  (observed with angles2[0] and apos.trType 3 besides, `TODO(spec)`). Looped effects (playLoopedFx): eType 8, the
  effect index in scale, the repeat delay in ms in angles2[1], origin2 (0, 0, 1). Radius triggers are in the
  baselines only (eType 0, origin and angles). Every entity of the world is in the gamestate's baselines.
- Temporary event entities: eType = 10 + event (observed: bullet impacts 192 with surfaceType, eventParm and the
  shooter in otherEntityNum; the obituary 208 = 10 + 0xc6 with the means-of-death byte in eventParm, victim and
  attacker as in docs/spec/mp-hud.md). openiw2 sends the obituary so, but not to a client in a killcam (docs/spec/mp-hud.md
  "The live world and the killcam"). Event entities take the lowest free number from 72
  (observed for the impacts: numbers of map entities the game freed); openiw2 takes the lowest number from 72 that no
  living map entity, wire entity or other event holds (`TODO(spec)`: the server's free-slot delay).
- Script origins are sent like script models (observed: 617 and 618 on mp_toujane are the script origins of the two
  exploder effects, eType 6, typeIndex 0, angles towards the effect's second point); with them the looped effects
  take the same numbers as on the 1.3 server. A model set by setModel is registered at that call. The
  viewModel field (ps+0xe4) carries the model index of the setviewmodel model; the network client takes the hands from
  it.
- Dropped weapons (weapon_<name> items) are eType 3 with the weapon number in typeIndex (observed; openiw2 sends
  them so). Bodies: cloneplayer takes entity 64 + (counter % 8) (0x811eaa4; the body that held the slot is gone, in a
  local game too) and the body is eType 2 with the client number and eFlags `(old & 2) ^ 2 | 0xa0000` (cloneplayer
  0x80fcc76 at 0x80fcd20; observed 0xa0002, later 0x20002: the body's think, deathAnimDuration ms after the clone, clears 0x80000 (0x80fcc48); openiw2 keeps it that long and its client starts the death animation only with it, docs/spec/mp-hud.md "Bodies in the killcam"). The body's legsAnim and
  torsoAnim are the dead client's player-state animations (ps+0x7c and ps+0x84, copied at 0x80fcf1d..0x80fcf38), so
  the client can pose it in the death animation. openiw2 sends the node number of the death animation in the
  multiplayer animation tree in both, without the toggle bit (docs/spec/mp-players.md "Animation numbers on the wire";
  `TODO(spec)`: the 1.3 entry order). A dropped weapon has the weapon's world model.
  The model of a body (MP client, VAs in the patch 1.3 MP executable): the client keeps a client-info record of its own
  for each of the eight body entities (an array of 0x4b8-byte records indexed by entity number, the 64 clients' records
  being a separate array; freed in the loop at 0x4c0d32). When a body entity is reset (new in the snapshot, or its eFlags
  bit 2 differs from the drawn state's: the reset at MP 0x4df100 described with the entity events below; its type 2
  case at 0x4df1f7..0x4df290), it copies the record of the body's client (the client number +0x90) into the body's record
  (0x4df0b0, the whole record): always while the body has eFlags 0x80000, and otherwise only when the body's record has
  no body model (byte +0x40) or holds another client (+8, the client number the client-state loop stores at 0x4df7d3).
  The body is drawn from its own record (0x4dc840 -> 0x4fb250: no model and no attachments without a valid record with
  a body model). So a body keeps the model and attachments its client had when the body appeared, after the client
  leaves (whose record the client-state loop clears, 0x4df540..0x4df5a3) or joins again with no body model yet; a body
  first seen when its client is already gone gets an empty record and is not drawn. The copy drops every attachment
  whose tag is `J_Spine4` (0x4df0d0..0x4df0eb, string 0x5b6bb8); the client states openiw2 sends carry no tags, so no
  attachment is dropped there. openiw2: `netgame::BodyInfos` keeps the eight records per wire number and is updated
  once per applied snapshot.
  The reset also places the entity afresh: it copies the new state over the drawn one and evaluates the position and
  angle trajectories at the client time (MP 0x4df137..0x4df160, the time at 0x1513c30) into the drawn origin and angles,
  so nothing of the place or pose the entity number had before carries over. openiw2 keeps one client entity per body
  slot; once the queue of eight wraps, a new body takes an entity that held an old body elsewhere. `World::mpSetRemoteModels`
  reports such an entity (its death animation key, node and teleport bit, changed; `takeMpRemoteResets`) and the front
  end drops its previous-frame place and pose, which it would otherwise interpolate from for the rest of the server
  frame: the dying player vanished at his death and the body appeared a moment later (tests/test_mpdeathvanish.cpp).
- Player eFlags (observed with two test clients): 4 crouched, 8 prone, 0x40 while firing: the movement code clears it every
  command and sets it when the attack button is held, pm_type is not 5, pm_flags has no 0x1000, the weapon state
  (+0xd8) is 0 or 3 and a further check passes (0x80e8bc6..0x80e8c38; `TODO(spec)`: 0x80ed5fc). The bits 0x20 / 0x40
  cleared at 0x807b3ba belong to the collision world's area nodes, not to an entity state. A client that is not
  playing (spectator, dead) has no entity; openiw2 does the same and no longer sends its own 0x20 bit for players.
  The player state carries the same eFlags (+160; 2 for a spectator) and pm_flags 0x800000 while playing, 0x1000000
  as a spectator (observed). 0x80000 appearing some time after going prone is the prone timer: the stance step's
  crouch-to-prone stage starts the jump flag with pm_time 1800 when no timer runs (0x80e4f39 -> 0x80dc7ee,
  docs/spec/pmove.md "Stance requests"); it is sent with the rest of the jump state (section 10, "Jump state from the
  snapshot"). Its eFlags bit 0x100000
  says that the client has voted in the running vote (docs/spec/mp-vote.md); a followed view (killcam) keeps the
  spectator's own bit.
- The remote view finds the map entity of a wire number by the same rule, so both sides spawn the map in the same
  order.
- Map entities late in the map list (openiw2): the rule above has 936 numbers (72..1007) and a map's entity list is longer on
  some maps (a turret at position 1695 on mp_burgundy; places up to about 8700 on mp_brecourt). Such an entity gets a free number
  like a later entity, and its entity state carries its position in the map's entity list in `constantLight`, which map entities
  do not use (0 when the number follows the rule). This holds for turrets (eType 9) and for script models and script brush
  models (eType 6). The remote view takes the map entity of a wire number from that field when the entity state is in the
  snapshot: a turret's otherEntityNum in a gunner, the view lock entity of the own player state, the source of a turret's
  bullet and the aim and fire events of the turret itself, the entity of a general state, and the entity a bolted script effect
  names. Without it a turret was neither aimed nor mounted on the network client (a gunner stood beside the gun), and a script
  model or brush model was not bound to the client's copy of the map entity: the copy stayed hidden and not solid as an
  entity the server does not send, and a loose model took its place. Measured on all 15 maps with the
  gametypes dm, tdm, ctf, sd and hq: entities past the numbers occur on mp_brecourt (every gametype, 6 to 12 script models and brush models),
  mp_burgundy (sd, 8), mp_farmhouse (dm, tdm, ctf, 1) and mp_rhine (sd, 10), and turrets past them on mp_brecourt, mp_burgundy and
  mp_trainstation; brush triggers and script origins past the numbers are not drawn on the client and need no binding.
  Tested end to end with a UDP client: tests/test_mpwirerange.cpp (ctest `mpwirerange_e2e`; 64 sent entities past the numbers,
  none bound before the change). `TODO(spec)`: how the 1.3 server numbers such entities; the field is openiw2's own.
- The network client draws only what the snapshots carry: the world model, the static models compiled into the map
  (misc_model) and the entities of the current snapshot. A map entity the server does not send (one the gametype
  script deleted, such as the objects of the other gametypes: the sd bombs and their targets, the ctf flags, the hq
  radios) is neither drawn nor solid on the client; openiw2 spawns the map locally to keep the numbering, so the
  remote view hides every map entity with a model that the newest snapshot lacks and shows it again when it returns.
  A map turret (eType 9) counts as sent, is shown again like any other when it returns and is hidden while its
  entity state has openiw2's hidden bit (0x20, as a script model); its aim (pitch, yaw relative to its angles) is angles2[0] / [1] (docs/spec/turrets.md "Multiplayer").
  Tested with bots on the guns of mp_toujane (sd and dm) and a network client: tests/test_mpbotturretview.cpp (ctest `mpbotturretview_e2e`) checks every frame
  that each turret of the newest snapshot is drawn on the client while the bots mount, fire, leave and die on the guns and the sd rounds restart.
- Other players are drawn with the body model (+8) and the attached models (+12..+32) of their client state, for
  network players and bots alike (bots have client states like any client).

### Player state

The 1.3 server always fills: commandTime, origin, view angles, view heights (current 60 standing, target), speed 190
and gravity 800, the bounds (-15 -15 0 / 15 15 70 standing), viewLockEntity 1023, hintStringIndex -1,
groundEntityNum (1022 on the ground), clientNum, hintType (+0x598) and hintStringIndex (+0x59c) from the client's use search (mp.md "Use search of every client"; 0 and -1 when it finds nothing), the weapon fields and health in stats[0] / max health in stats[2].
Weapon fields: current (+0xd4) and offhand (+0xd0) weapon numbers, the owned-weapon bits (+0x544, bit = weapon
number), the slot word (+0x554: the weapon number of slot k in byte k, primary in byte 1, primaryb in byte 2; the
1.3 server's setWeaponSlotWeapon for primaryb with an empty primary gives into primary and then moves the byte to
primaryb, 0x80fc285..0x80fc30d), the first-person model index (+0xe4, viewModel), reserve ammo (+0x144) and loaded
rounds (+0x344) by ammo slot and clip slot: observed, the slot of a weapon is the position of its ammoName (clipName)
among the distinct names of the weapon list in list order, 0-based (webley 4, sten 5 on mp_toujane);
`TODO(spec)`: the assignment routine (near the "BG_FillInAmmoItems" error text). Open difference: the pistol of
setWeaponSlotWeapon has a loaded clip on the 1.3 server and an empty one in openiw2 (`TODO(spec)`: the give's clip
fill).
openiw2 fills the same; boundsMax[2] stays 70 in every stance (observed). HUD elements: the 1.3 server puts
the elements with `archived` set (the default of a new element) into the part at +0x1728 and the others into the part at
+0x7a8 (0x8104882; docs/spec/mp-hud.md "What the killcam client draws"). The score elements seen at +0x7a8 clear
`archived` in their scripts. openiw2 fills the parts the same way. `snapFlags` is 4 on the
first map; the bit flips with every map_restart (observed with the 1.3 server after sd round restarts) and openiw2
flips it on a new map and on a map_restart.

### openiw2 choices (no 1.3 counterpart observed yet)

- Script entities with a model that are spawned at run time (grenades, flags, the bomb, bodies) are eType 6 with their
  model index (the 1.3 server's missiles are entity type 4, ded 0x810e720 / 0x810e9a2; `TODO(spec)`: that type's entity state, which openiw2 does not send).
- Trajectories: a grenade, a rocket and a falling dropped weapon carry their movement in `pos` (and a turning
  grenade in `apos`) as the Quake III trajectory the server itself runs them with (SP 0x4fae80, docs/spec/grenades.md;
  the MP client's trajectory evaluator is 0x513df0 and its entity placement 0x4cda50 evaluates every trajectory but a
  player's at the drawn time, section 10 "Client time"; `TODO(spec)`: the server's evaluator VA and the cgame's use
  for the entities below): type 5 gravity (`base + delta * t - 400 t^2` in z, t in seconds since `trTime`) for a flying grenade or
  weapon, type 2 linear for a rocket and for a grenade's angles, type 3 linear stop (the move ends after
  `trDuration`) for a sliding weapon, type 0 at rest with the base at the origin. A network client does not step
  such a model from snapshot to snapshot: it evaluates the trajectory of the snapshot it draws (the newest one at or
  before the models' drawn time; section 10 "Snapshot rate" has that time) at that time, every rendered frame
  (`RemoteView::placeTrajectories`), so a thrown grenade flies at the frame rate. A
  bounce or a stop re-bases the trajectory on the server at the hit point with the time of the frame's end (the
  missile waits there for the rest of that frame); when a later snapshot the client holds carries such a re-based
  trajectory (the first one that differs, searched through every later snapshot), the client ends the old path where
  it passes closest to the new base (searched over the game frame before the new start time, or over the span of the
  two snapshots when that is longer) and holds the model there until the new path starts, instead of running the old
  path through the wall and back (openiw2 rule; `TODO(spec)`: the MP cgame's handling). A model the drawn snapshot
  lacks (thrown since) waits at the start of the path of the first later snapshot that holds it, and any path
  evaluated before its start time stays at the base (before, a model only the newest snapshot held was drawn where
  that snapshot has it until the drawn pair reached it, and then went back to its start; tests/test_mpnetgrenade.cpp,
  the lob's reversals). A grenade held in a hand (cooking) is sent
  stationary at its origin, not on its throw parabola.
- Grenade bounces (VAs in the 1.3 Linux dedicated server and the patch 1.3 MP executable): the server's missile impact
  (ded 0x810d512) stores the surface type of every hit (trace surface flags >> 20 & 0x1f) in the missile's entity
  state `surfaceType` (ded 0x810d54f); a bounce that the bounce code reports (the velocity changed by more than 100, the
  float at ded 0x815ae3c, and not off a character; ded 0x810d1a8) and that did not start in solid adds EV_GRENADE_BOUNCE (0xbb) with the surface
  type as parameter to the missile's own event ring (G_AddEvent ded 0x811f232 at 0x810d5ba: events[sequence & 3],
  eventParms[sequence & 3], sequence + 1). There is no separate potato event in multiplayer. The cgame's handler
  (MP 0x4e1524) plays the bounce sound of the entity state's surfaceType (the `grenade_bounce` family by surface,
  registered at MP 0x4bf9c9 by the same per-surface builder as the explosion sounds) at the entity's drawn position and
  the impact table's grenade bounce effect for that surface (the table's slot +0x2e0 + 4 · surfaceType; no effect, no
  call). The effect's direction is the event parameter put through the direction-byte decoder (MP 0x4268c0: a byte
  0..161 selects one of 162 unit vectors in the table at MP 0x5ce768, 12 bytes each; any other value gives the zero
  vector). As the server's parameter is the surface type and not a coded normal, the direction is a fixed vector per
  surface, whatever the wall's normal is: e.g. (−0.526, 0, 0.851) for surface 0, straight up for 5 (concrete) and
  (−0.5, 0.809, 0.309) for 22 (asphalt). An axis is built around it (MP 0x427410) and the effect is played at the
  entity's position (MP 0x499740). The shipped `fx/iw_impacts.csv` names no effect in any of its 23 `grenade_bounce`
  rows, so with the game's own data a bounce is only heard; the direction shows with a table that has one.
  Event check (MP 0x4e1a90): a temporary event entity (eType above 10) plays its event once. Any other entity's ring
  is played from the last sequence played (cent +0x1e4) up to the ring's sequence, at most the last four; a ring
  sequence of 0 plays nothing and stores 0, and a sequence below the stored one is taken as having wrapped (the stored
  one drops by 256). The event's parameter is put into the entity state's eventParm (+0xa0) for the handler and the
  old value restored. The check runs for the entities of a snapshot when it becomes the next one of the drawn pair
  (called from MP 0x4dfc4e in the function that sets the next snapshot, which CG_ProcessSnapshots, MP 0x4dfda0, calls
  once the clock has passed the previous one).
  What a new entity's ring plays is decided before that check, in the same function: an entity of the next snapshot
  that was not in the previous one, or whose teleport bit (eFlags 2) differs from its drawn state's, is reset (MP
  0x4dfb40..0x4dfb5b calling MP 0x4df100), and the reset sets the last played sequence by entity type (the jump table
  at MP 0x4df2b0): 0 for types 0 (general) and 4 (missile; the server's grenade and rocket launches store type 4, ded
  0x810e720 and 0x810e9a2), the ring's own sequence for types 1 (player), 3 (item) and every type above 4 (script
  movers 6, turrets 9; MP 0x4df29e), and for type 2 (a player's body) one or the other (MP 0x4df1f7..0x4df283). So a
  missile that comes into the snapshot with bounces behind it plays them (its last four at most) when it is first
  drawn, while a player's, an item's, a script mover's or a turret's ring starts silent. openiw2: the
  server keeps the bounce events per grenade (`GrenadeState::bounceEvents`) and sends them in the grenade's ring with
  `surfaceType`; the network client checks the missiles' rings of the snapshot after the one the missiles are drawn
  from (`RemoteView::missileEvents`, after `placeTrajectories`), so the sound starts where the drawn grenade is; a
  snapshot not newer than the last one checked is skipped (the drawn time steps back with a clock reset, and an older
  ring would play its last four events again), a much older number (a new connection) starts the rings afresh. A
  model first seen takes 0 as its last played sequence, as the original's missile does; openiw2's server sends its
  missiles with the script movers' type 6 (`TODO(spec)`: the type 4 entity state, whose model is the weapon's), so the
  rule is applied to every trajectory model, and only the bounce event is read from the ring. The effect points along
  the surface's table vector (`World::mpBounceDirection`, the 23 table entries of the surface types; before, straight up). Before,
  the bounce sound and effect played only on the listen host (the server's own world): a network client heard no
  bounce at all (in 0.2.5 as well). In a killcam the archived missiles carry a ring per spectator with the bounces of the
  frames shown so far, and the bounces a live grenade made while its client was in a killcam are blanked in the ring that
  client gets afterwards (docs/spec/mp-hud.md "The live world and the killcam"). Test: tests/test_mpnetgrenade.cpp (the effect along the table vector with a test table; a missile first seen with 2 or 9 events plays 2 or 4; one sound per server bounce event, at the drawn
  grenade, with 20 snapshots a second, one per game frame, and with 60, between the frames).
- A grenade's spin after a wall bounce: the bounce adds (rand & 0x7f) − 63 to the pitch spin and wraps the sum as an
  angle into [0, 360) (ded 0x810d179..0x810d19d through the AngleMod of ded 0x80a8432, the same as SP 0x525ed0..0x525f27,
  docs/spec/grenades.md), so a grenade thrown with 675..765 degrees a second turns at 0..109 or 252..360 after it,
  while the roll keeps its rate; the client draws the angular trajectory it is sent (MP 0x4cda50 evaluates apos at
  the drawn time). The slow tumble after a wall is the original's.
- Missile explosions: an event entity of type 10 + 0xbc (grenade) or 10 + 0xbd (rocket) at the explosion point
  (pos.trBase), the weapon number in `weapon`, the surface type in `surfaceType`, the direction in origin2, kept 1 s
  and numbered as the other event entities. The client plays each (number, `time`) pair once: the surface sound and
  impact effect of the projectile's explosion type and the weapon's projExplosionEffect / projExplosionSound, as a
  local explosion does, without damage. `TODO(spec)`: the 1.3 server turns the missile entity itself into the event
  and sends the direction as a direction byte in eventParm.
- HUD elements: the elements the client sees (all, its own client elements, its team's), up to 62. Types: 1 text, 2
  value, 3 timer, 4 material, 5 timer up, 8 / 9 clock, 13 waypoint; alignments, fonts and colours (RGBA bytes) as
  small indices of openiw2's tables; times in server time, shifted by the client. Texts are localized-string indices;
  a plain (not localized) text is stored with a leading `"` in the localized-string table.
- Objectives: state, position, team and icon in the objective array.
- Obituaries: an event entity of type 10 + 0xc6 (kept 1 s, numbered as the other event entities above), victim in
  `otherEntityNum`, attacker in `attackerEntity` (1022 none) and the byte of docs/spec/mp-hud.md in `eventParm`; the
  client plays each (number, `time`) pair once.
- Server commands: script menus `t` / `u`, prints `f` / `g`, chat `h` / `i` (docs/spec/mp-chat.md), `v` for
  setClientCvar, all to the receiving client; the client's `say` / `say_team` go to the game's say function. A
  localized message carries its parameters behind 0x15 (observed: `MP_CONNECTED` 0x15 name, `v cg_objectiveText`
  with `MP_GAIN_POINTS_BY_ELIMINATING` 0x15 `50`). Further letters (VAs in the 1.3 Linux dedicated server):
  `B` (`n` with persist) to every client at a fast restart, right before its connect (0x808bffb..0x808c019; the client's
  handler is the cgame restart 0x4d0f40, docs/spec/mp.md "Fast restart"); `K` from closeInGameMenu (0x80fbed2); `I "1"` when giveWeapon gives a weapon the player did not have (0x80f9b8c,
  0x80f9cf5); `C <weapon number>` when the offhand weapon changes (0x8120e44, from the give at 0x8120c0f /
  0x8120c9d and a script method at 0x80fa381); openiw2 sends all three (`C` from the change it sees each frame). The 1.3 server sent the connect message
  with a space instead of a command letter (observed), openiw2 sends `f`.
- A dropped client (kick, clientkick) gets the letter `w` with the reason in quotes (0x808f252, e.g. `EXE_PLAYERKICKED`;
  a second variant at 0x808f226 sends the client's name, `^7`, the reason and ` PB`). The openiw2 client disconnects
  with that reason and can connect again. The client treats it as an error drop (see "Client, server command `w`" below).
- The synced dvars of configstrings 142..333 (section 11) are the client's dvars: the openiw2 client sets each one when
  its value changes (the serverinfo menus read `ui_<gametype>_scorelimit` / `_timelimit`, made server-info cvars by the
  gametype scripts, e.g. `dm.gsc:127-135`). `TODO(spec)`: the 1.3 client routine that applies them.
- The weapons of network players run on the server (section 13).
- Hosting from the menu: the original registers the latched dvar `dedicated` (int 0..2, MP 0x434040); when a latched
  change takes effect (checked every frame, MP 0x434dc0) a non-zero value becomes read-only and the client is shut down
  (CL_Shutdown, MP 0x4116d0), leaving a server without a local player; value 2 also talks to the master server (MP
  0x4b8860). Both a listen server and a dedicated one take LAN clients. openiw2: a game started from the menu always
  takes network clients; with the dedicated choice the window closes and the process becomes the server with a
  console window (docs/spec/mp-ui.md "Dedicated start").
- Server socket (NET_OpenIP, MP 0x4678c0): the UDP socket is bound to the address of `net_ip` (default: every
  interface) and to `net_port`; when that port is taken it tries the next one, up to ten ports in all (net_port + 0
  .. + 9, loop at 0x467953..0x467971), and writes the port it got back into `net_port` (0x4679d1). With none free
  it prints a warning and the game runs without a network socket. A second server on the same machine therefore
  lands on 28961, which the LAN browser still asks (section 12, ports 28960..28963). openiw2's listen server
  (iw2view, and so the app) follows this rule; it binds every interface, answers `getinfo` / `getstatus` to the
  broadcast and to its LAN address alike, from the same socket. Tested: tests/test_listenbind.cpp.

## 12. LAN server browser

The join-server menu (`ui_mp/joinserver.menu`) lists `FEEDER_SERVERS` (feeder 2) in 11 columns; the uiScripts
`RefreshServers`, `JoinServer` and friends are dispatched by name in the MP UI script handler (VAs in the patch 1.3
MP executable: the `JoinServer` name is referenced at 0x53588c). openiw2 (`src/net/lanbrowser.cpp`): a refresh sends
`getinfo xxx` to the broadcast address on ports 28960..28963 and collects every `infoResponse`; the columns are 2
host name, 3 map, 4 players `clients/sv_maxclients`, 5 game type, 10 ping (time to the reply), the icon columns stay
empty. `JoinServer` connects to the selected row and loads its map as a network client. `TODO(spec)`: the 1.3
client's LAN port range, sorting (`ServerSort`), favourites, filters and the icon columns.

## 13. Network players in combat

Sources: VAs in the 1.3 Linux dedicated server (`0x8…`) and in the patch 1.3 MP executable (`MP 0x4…`).

**Buttons.** The user command's buttons are the bits of section 6 (the base command at 0x80689a6 shows prone 0x100,
crouch 0x200, lean 0x40 / 0x80 and aim 0x1000); the rest are the client's button bits of docs/spec/weapons.md:
attack 0x1, melee 0x4, use 0x8, reload 0x10, use-or-reload 0x20, jump 0x400, stance held 0x2000, binoculars 0x4000,
hold breath 0x8000, frag 0x10000, smoke 0x20000. The movement (`inputFromUsercmd`, shared with the client's prediction)
takes the moves, angles, jump, stance, lean, aim and hold-breath bits. Hold breath (MP 0x4f2aa0, the same rules as the
SP 0x4dd350) needs, besides the 0x8000 bit (usercmd +8) and aim fraction 1, a weapon with an aim overlay reticle (def
+0x278 non-null) that is not of class item (def +0x7c != 9); its flag is pm_flags 0x4000, the sway scale ps+0x5b4 and
the timer ps+0x5b8 (wire fields breathHoldScale / breathHoldTimer). Both the server's movement and the client's prediction
therefore take that weapon test from their weapon side (`WeaponMove::breathWeapon`); without it the scope sway is never
steadied in a network game. The cgame breath sounds (MP 0x4d5e30) read pm_flags 0x4000 of the predicted state. Script queries `useButtonPressed`,
`attackButtonPressed` and `meleeButtonPressed` read a network player's command buttons (masks 0x28, 0x1, 0x4 as for
the local player); `isOnGround` reads its movement state.

**Weapon byte.** openiw2 sends the selected weapon as its weapon number (the 1-based position in configstring 7, 0
none; section 11). The
server takes it as the weapon to change to only when it changed since the previous command and the player owns the
weapon; a scripted weapon change (`$weapon`) wins otherwise. `TODO(spec)`: confirm the user command's byte against
the 1.3 client (the player state uses the same numbers) and the offhand byte.

**Server side (openiw2).** Every network player has the weapon state machine of the local player (PM_Weapon,
docs/spec/weapons.md) fed by its commands: fire, aim, reload (press of 0x10 / 0x20), weapon change, melee, frag and
smoke (cooking as for the local player), binoculars. Its shots, melee blows, grenade throws and grenades that go off in
the hand use the same game functions as the local player (FireWeapon with the hip / aim spread, the melee traces, the
throw, the in-hand explosion), so damage, death, obituaries and the script callbacks are the same. A dead player
(pm_type 4) holds nothing; the next life starts with a fresh weapon state. `disableWeapon` puts the weapon away.
Lag compensation: a network client's bullets are fired with the antilag rewind (docs/spec/mp-hud.md "Antilag").

**Shot direction and spread.** What the bullet of a hand weapon is fired along (the listen server of the MP
executable runs the same code as the dedicated server; both addresses are given where both were read).
- Gun angles. ClientThink (0x80f5d2e) works out a gun pitch and yaw for the client (client +0x27d8 / +0x27dc, stored
  at 0x80f63c0 / 0x80f63cf; MP 0x500288 / 0x50028e) before it runs the command's move (the call at 0x80f63de, MP
  0x500294). Nothing before that point writes the player state's view angles, so they are still the ones the
  previous command left (its angles plus delta_angles, section 10 "View angles") or SetClientViewAngle set since.
  The only other store (0x80f69ad / 0x80f69be in 0x80f6916, MP 0x500776 / 0x50077c) zeroes both for a spectator in
  the frame-end routine; the only reader is the muzzle routine below.
- Their value: the view angles (ps+0xe8) plus the shared view-angle offsets (0x80f24c8, called at 0x80f606c and
  summed at 0x80f6090; MP 0x4f6cb0), the four steps the client adds to its first-person view at MP 0x4cee10:
  the damage kick in pitch and roll (MP 0x4f6780; from the damage time and the damage's pitch and roll the server
  keeps for the client, client +0x2840, +0x2848, +0x2844); the idle sway of a weapon with an aim overlay reticle (MP
  0x4f6890: `adsIdleAmount` / `hipIdleAmount`, def +0x2c8 / +0x2cc, by the aim fraction, times the stance factor
  +0x2d8 / +0x2dc and the hold-breath scale ps+0x5b4, on a phase the routine advances itself); the bob of such a
  weapon's aimed view (MP 0x4f6a30); and, off a turret with an aim fraction above 0 and `adsViewBobMult` (+0x288)
  other than 0, the aimed view bob (MP 0x4f6bc0). For a weapon with `aimDownSight` (+0x32c), an aim fraction above
  0 and no overlay reticle (+0x278 null; 0x80f62b0..0x80f634c, MP 0x500196..0x5001c1) the result is then turned by
  the weapon's own angles (0x80f1c60, MP 0x4f66f0, with the server's copy of the gun sway 0x80f2524 / MP 0x4f6cf0,
  the gun bob and a gun kick spring of its own): the axis of the weapon angles is taken in the frame of the view
  angles and turned back into angles. The server's gun kick comes from its own run of the recoil routine (the fire
  event hook 0x80f7b38 calls 0x80f095a at 0x80f7b8c for the events 0x9e..0xa0 and 0xaf; MP 0x4ff940..0x4ff985);
  that run's view kick is thrown away, the view kick the server fires along is the client's, in the command angles.
- Muzzle (0x81207ec, MP 0x527e10): the axes of {gun pitch, gun yaw, the view's roll} and the eye (0x80f8916, MP
  0x4fdd30): the origin raised by the view height (ps+0xf8), moved by the vertical and the horizontal view bob
  (0x80f0c3a, 0x80f0cfa) and by the lean offset (0x80b8c98 with the view yaw ps+0xec and the lean fraction
  ps+0x4c), and not lower than 8 units above the origin (0x80f8ac5..0x80f8af4); on a turret the turret's tag
  instead. There is no gun offset as in single player (docs/spec/weapons.md "Shot direction and muzzle").
- When: the fire event is handled after the move (ClientEvents 0x80f52da, called at 0x80f653b; fire at 0x80f546e),
  with the antilag time client +0x289c while g_antilag is on (0x80f548c) and the level time otherwise (0x80f54a5).
  So the shot of command N leaves the eye as N's move left it, along the view from before that move.
- Spread angle (FireWeapon 0x8120870, MP 0x527e70): from the hip spread range of the view height (0x80ec8cc, MP
  0x4f2580), min + (max - min) * scale, and with the aim fraction at 1 `adsSpread` (+0x4bc) + (max - adsSpread) *
  scale. The scale is client +0x2810, which the frame-end routine sets to the aim spread scale ps+0x5d4 / 255
  (0x80f77f7, MP 0x501147): a shot uses the scale of the end of the last server frame, not what the weapon step of
  its own command made of it.
- Spread point (0x811fa70, MP 0x527350): two numbers of the C runtime's random sequence, the first the angle around
  a disc, the second the radius. The end point is the muzzle plus forward * range plus the disc point * tan(spread)
  * range along right and up (0x811fac8, MP 0x5273f0); the range is 8192, for a weapon of class `spread`
  `minDamageRange` with a disc point of its own per pellet (0x81203d4, MP 0x527af0). The sequence is the
  process's: it has no seed per shot and nothing in it is known to the client.
- The weapon step's part of the aim spread scale (the shared weapon code): a weapon coming up sets 255, the
  alternate weapon at least 128 (MP 0x4f361a, 0x4f3790, 0x4f3817); a prone player whose command has a move, and
  the melee states 10 and 11, set 255 (MP 0x4f5680..0x4f56a3); a shot with the aim fraction below 1 adds
  `hipSpreadFireAdd` * 255, kept at 255 (MP 0x4f46e0..0x4f4728). The server's damage feedback adds the damage count
  (MP 0x4fed41..0x4fed8d).
- The 1.3 client fires no bullet of its own: its fire event traces nothing ("Entity events" below) and every impact
  is a server event, so the two sides never have to agree on a direction.
openiw2's client draws the world impacts of its own shots at the press ("Bullet hit events" below), so there the
server and the shooter's prediction must fire the same bullet. One function fires it on both sides
(`netgame::fireShot`, src/netgame/netshot.cpp) from values both have (`netgame::ShotAim`):
- direction: the view the previous command left in the player state. The server takes its view angles before the
  move; the prediction (`Predictor::shotAim`) the snapshot's view angles for the first command after the snapshot,
  and for a later one the previous command's angles plus delta_angles with the predicted prone turn;
- muzzle: the origin after the command's move, raised by the view height, plus the lean offset along the command's
  own view yaw;
- spread angle: from the aim spread scale before the command's move, the same for every shot of the command. This
  is the nearest rule to the frame-end scale that a prediction can follow: which commands a server frame runs is
  not known to the client. The weapon step's part of the scale is applied in the order given above on both sides;
- spread point: a sequence of its own per shot, seeded from the command's time as the client sent it and the
  shot's number within the command (`netgame::shotSpreadSeed`; the pellets of a `spread` weapon go on in the shot's
  sequence). A deliberate deviation: without it the predicted impact is not the server's. Its price: the point is
  a function of two numbers the client sends, so a modified client could work out the spread point of a shot
  before it fires and aim against it, or pick the command time that gives the point it wants (a millisecond either
  way is another point): for such a client the spread is gone. "The spread seed" below weighs the ways to close
  this against what they cost, and "Spread check" is what the server does about it. A server that wants the 1.3
  behaviour only has to stop seeding (`World::fireSpreadSeed`; there is no setting for it yet), and the
  prediction's impacts are then its own again. Every other shooter (the host's own player, bots, turrets, single
  player) keeps the world's sequence.
Left out on both sides, so they stay in step: the four view-angle offsets, the aimed weapon's own angles, the view
bob at the eye, the 8-unit floor and the damage's spread add (the server keeps no weapon-view state for a client).
The sights a network client draws can therefore differ from its bullet by the gun kick and sway of an aimed weapon
and by the sway of a scoped rifle. TODO(spec): the server's inputs of the idle phase and its timing (client
+0x287c, +0x2898) and of the weapon angles (client +0x284c..+0x2890) were not read to the end.
A command the server never gets (lost beyond the redundancy of section 10) shifts "the previous command" for the
next shot; so does a view the server set that the snapshot has not brought yet. A played shot the server fires on
another command than the predicted one ("Predicted weapon") has another seed: its impact is then not the server's.
Tests: tests/test_mpnetcombat.cpp (`ownShots`) joins the predicted bullets of a whole mp40 magazine, fired in one
burst while the view turns and the player strafes, with the server's by their seed: all 32 pair up, with the same
start and the same direction (the bound checked is 0.5 degrees), while the kick in the command angles reaches 9.8
degrees, which is how far apart the rule before put the two bullets (the server fired along the command without the
kick, the client along its kicked gun). tests/test_netshot.cpp (the seed, the kicked view, the prediction's shot
inputs and aim spread notes), tests/test_mpweaponevents.cpp (the server's shot follows the shot inputs, not the
command's own angles; the same seed gives the same bullet).

**The spread seed: what a client could do with it, and the options.** openiw2's own question; 1.3 has no shared seed.
What 1.3 has: the spread point comes from the server process's random sequence, which takes nothing from any client
and is never sent, and its client draws no impact of its own. A client learns the point of a shot from the impact
event, after the bullet. (The sequence is no secret in the strict sense, it is a small generator and every impact
shows two of its numbers, but which numbers a shot will get depends on everything else on the server that draws from
it.) The recoil is another matter: the kick is the client's own on both engines, a modified client can cancel it, and
1.3 could not stop that either. It is not a goal here.
With the shared seed two things are open that 1.3 did not allow, both ending in bullets that go where the view points:
- turning against the point. The shot of a command is fired along the view the command before left, and the client
  makes both commands; it can work out the point of the coming shot and turn the earlier command's view the other way
  by as much;
- picking the point. The command's time is the client's to choose within the server's limits, and a millisecond
  either way is another point. Of k times to choose from, the best point lies at 1 / (k + 1) of the spread on average;
  the client can as well pick the point that lies towards its target.
The rule behind every option: what a client knows of the point before the shot can be used; what it learns after the
shot (the impact event tells it anyway) cannot. And the prediction draws its impact at the press. So a prediction that
draws the server's point needs that point before the shot: predicted impacts that are the server's, and a point no
client knows in advance, exclude each other.

| option | closes it | hit marker | blood with the marker | the shooter's predicted world impacts | work |
|---|---|---|---|---|---|
| (a) a seed keyed with a secret of the server (per match or per life); the prediction draws without it and is put right by the impact event | yes | as now | as now (both are the server's events) | not the server's; putting them right means moving a mark that is drawn and a sound that was played | medium |
| (b) the seed revealed after the shot (a number of the server in the next snapshot) | yes | as now | as now | as (a): the reveal comes after the press, and tells nothing the impact event does not | medium, and a field on the wire |
| (c) commit and reveal (the server sends a hash of the seed first) | yes | as now | as now | as (a); it only proves to the client that the server kept to its seed, which nobody doubts | high |
| (d) the seed given to the client after a delay | only when the delay ends after the shot, and then it is (b) | as now | as now | as (a) | medium |
| (e) spread on the server alone, the client draws the server's impacts (what 1.3 does) | yes | as now | as now | they wait for the round trip, which "Bullet hit events" below set out to avoid | small |
| (f) the prediction draws a point of its own sequence and keeps it | yes | as now | as now | drawn at the press, but not where the bullet went (measured below) | small |
| (g) the seed stays; the server checks the shots against the views ("Spread check") | no: it finds the plain ways of using it, after the fact | as now | as now | as now | small |

None of (a) to (f) touches the hit marker or the blood: both come from the server's events alone since "Bullet hit
events". What they all give up is the predicted world impact being the bullet's. Measured for (f), which is also what
(a) to (d) show until they correct (the client's prediction drawing from its own sequence, an mp40 magazine fired
from the hip in the `ownShots` burst): the predicted and the server's bullet lie 2.4 degrees apart in the median, 4.3
at the 90th percentile, 4.9 at most, against 0 with the shared seed; where they meet the world the two impacts are
234 units apart in the median, 1001 at the 90th percentile and 2261 at most (two bullets a few degrees apart pass a
corner on different sides). The bound is twice the spread angle: nothing for a rifle aimed at rest, up to 1 degree for
an aimed submachine gun, up to 11 for a rifle or submachine gun fired from the hip at its widest. How it looks: the cloud of marks has the size it should have, and
the shooter has nothing to hold a single mark against, except
- a player inside the cone. The predicted bullet meets him and the server's does not: nothing at all is drawn for
  that round (the prediction draws nothing at a player, and the server's world impact of an own shot is not
  played). The other way round: a puff on the wall beside him, and his blood with the marker. It grows with the
  range: in bursts of three or four rounds at a standing player, none of 35 rounds at 250 units, 1 of 35 at 300,
  and 9 of 35 at 1300 (of the 20 rounds there in which either bullet passed through a box of the player's size);
  with independent points it cannot pass half of the rounds;
- the killcam and every other player, who see the server's impacts;
- a shot through a gap or past an edge, where the mark says the bullet stopped and the kill says it did not.
That is a visible change for fire from the hip at a player some way off, small beside the marker and the blood
staying right, but not nothing: none of (a) to (f) is free. Decision: the seed stays as it is and the server checks
(g). (f) is a change of one line in `netgame::fireShot` (the prediction sets no seed), and (e) the way back to what
1.3 does, should the check ever show the seed being used in earnest.

**Spread check (server).** openiw2's own (`netgame::SpreadCheck`, src/netgame/spreadcheck.cpp; per network client in
`WorldGame::clientThink`). The server has, for every bullet of a network client's hand weapon, the seed and so the
point of the disc (its direction and its distance from the middle) and the spread angle, and it has the view every
command of the client left. It keeps four tests per client, the first on the points alone, the other three sums on
the points against the views:
- radius: how the points' distances from the middle (0 to 1) are spread, against the even spread chance gives them:
  the largest gap, at 32 steps, between the part of the points within a distance and that distance. A client that
  picks its command times by their points has too many near the middle, or near whatever it picks them for;
- step: the turn of the view in the last command before the shot's view (the view the shot is fired along against
  the one before it);
- lead: the turn of the view over the last 100 ms or more before the shot's view (against the newest view at least
  that far back, not more than 400 ms; one view every 5 ms is kept);
- burst: the turn of the view since the shot before, when that was not more than 300 ms ago.
For the three turns the term is the cosine of the angle between the turn of the view and the opposite of the turn the
spread point gives the bullet (pitch, and yaw across the view; `netgame::spreadTurn`), 1 when the view went exactly
against the point. A turn larger than the point could account for counts by the part of it the point's size is (a
turn of 5 degrees says little about a point of half a degree); a turn below 0.02 degrees has no direction and is left
out, as is a shot with less than 0.1 degrees of spread, which has nothing to gain.
Why this cannot accuse a player who does not use the seed: for such a client the direction of the point is even
around the disc and has nothing to do with anything the client sent before the shot (the point is a mix of the
command's time; the player cannot know it; and what a player does after seeing where a bullet went is in the views
after that shot, which no sum of that shot reads). So each cosine has the mean 0 and the variance one half times its
weight squared, whatever the player was doing with the view: turning, strafing, pulling the recoil down, walking the
fire onto a target, with commands lost, late or sent twice on the way (the server counts the commands it ran). The
distances are even between 0 and 1. Each test is taken over the newest 128 counted shots and over all since the
client's last flag. A sum is divided by its standard deviation; for a sum of independent terms of this kind with
weights fixed beforehand the chance of z deviations or more is at most exp(-z^2 / 2), and about that when the weights
come from the earlier views, as here. The radius test is put on the same scale: twice the root of the count times
the gap, which chance takes past z with at most 2 exp(-z^2 / 2). The limit is 7, with at least 16 shots counted:
about 2.3e-11 for one look at a sum and 4.6e-11 at the gap, eight looks per shot (four tests, two spans), so about
one false flag in four thousand million shots. Only a turn against the point counts for the three sums: a view that
turns with the point gains nothing.
What happens: the dvar `sv_spreadCheck` (0 off, 1 the default, 2). With 1 a flagged client is logged (`spread check:
client <slot> (<name>) flagged, test <name>: ...`, with the deviations and the shots of both spans) and that test
starts again; with 2 the server also drops it with the kick's reason at the next game frame, where it has a hook for
it (`WorldGame::dropClient`: the dedicated server; a listen server logs only). The default only logs: the check costs
nothing and changes nothing a client gets, so it can always run, but a flag rests on the server's shot rule having no
tie between the point and the earlier views, which later changes to that rule have to keep true; a mistake there
should fill a log, not empty a server. Whether to drop is the administrator's call. `IW2_NET_TRACE` prints the sums
every 16 counted shots (docs/debug-flags.md).
How fast, on made-up clients over an honest player's view (tests/test_spreadcheck.cpp; counted shots to the flag,
median of 40 runs): the view turned against the point in the last command 32, for half of the shots 120, in every
command against the next command's point 73, held since the shot before 142, eased in over 80 ms 111; the command
time picked from 8 candidates 26, from 4 50, from 2 184, and from 8 with the nearest and the farthest point in turn
(the mean distance as chance has it) 226. On real connections (tests/test_mpnetcombat.cpp
`spreadCheckRuns`): the client that turns every command's view against the point fires an mp40 with a median of
0.07 degrees between bullet and meant view where the honest one has 2.1, and is flagged after 96 to 160 shots,
three to five magazines, from run to run (the recoil's kick is in the same views and turns them more than the points
do); the one that picks its command time from six is flagged in its third magazine.
Limits. The check finds, it does not prevent: a client keeps what it gained until the flag. Its tests are in the
source, and a client written against them gets through: one that uses the seed for a small part of its shots takes
long to find; one that picks a point near the middle for the shots that matter and far points for the rest, in the
proportions chance would give, has distances no test of the distances alone can tell from chance, and so has one
that picks points towards its target (the server would have to compare the points with the directions of the
targets, or fire each shot again with fresh points and compare the hits; not done). The view held against the point is the hardest of
the turns to tell from a player's own (one made-up run in forty got through four minutes). A client's mounted gun,
the bots and the host's own player draw from the world's sequence, where there is no seed to use, and are not
checked. Cancelling the recoil is not looked at.
Tests: tests/test_spreadcheck.cpp (no game data: the point and its turn; what is counted and what is not; 600
made-up honest sessions of two minutes, 385471 shots, with still, turning, pulling and correcting views and storms
that lose commands, and 800000 shots at the even cadences of a held trigger: no flag, no test beyond 5.0; at those
cadences a point's direction says nothing about the three before it, so a player who turns against the bullet he saw
is not taken for one who turns against the coming one; the nine kinds of use above, each flagged),
tests/test_mpnetcombat.cpp (`spreadCheckRuns`: with the dvar at 0 nothing is counted; an honest client's six
magazines, turning and strafing, pulling down and still, are not flagged; the two clients above are, and the second
is dropped with the dvar at 2), tests/test_mpweaponevents.cpp (the shot tells its seed and angle, the server's weapon
keeps them per command, and the view turned by `spreadTurn` points along the real bullet within 0.2 degrees),
tests/test_mplag.cpp (every run fails when the server flags one of its clients: they send the views they have, on
paths that hold, lose and repeat their commands; the run `mplag_spread` has both fire submachine guns from the hip
with the storms on both paths and needs 64 counted shots of each).

**Entity events.** Event numbers are indices of the event-name table at 0x8183da0 (pointers to the names, in order):
0x92 no ammo, 0x96 reload, 0x97 reload from empty, 0x9a raise, 0x9b put away, 0x9e fire, 0xa0 fire (last shot),
0xa1 rechamber, 0xa2 eject brass, 0xa3 melee swipe, 0xa4 melee fire, 0xa5 prepare offhand, 0xa6 use offhand (the
throw), 0xad / 0xae melee hit / miss, 0xb5..0xba bullet hits, 0xbb grenade bounce, 0xbc grenade explosion, 0xc5
grenade suicide, 0xc6 obituary (as used in section 11). A player's events travel in its entity's event ring
(`eventSequence` +164, `events[4]` +168, `eventParms[4]` +184, as in the Quake III entity state): openiw2 sends fire
(0x9e / 0xa0) for every player that shoots (host, bots, network players) and for network players also melee swipe and
fire, throw and suicide; the parameter is the weapon byte above (`TODO(spec)`: the original's parameters).
The network client plays the other players' rings from the newer snapshot of the drawn pair (`RemoteView::playerEvents`;
the cgame's event check runs when a snapshot becomes the next one of the drawn pair, section 11, MP 0x4dfc4e ->
0x4e1a90), so their shots, reloads and steps are paced by the drawn time as their bodies are. Before, they were played
from the newest snapshot when it arrived: a burst of late snapshots played its events at once, ahead of the drawn
bodies. A snapshot not newer than the last one checked plays nothing (an older ring would play its last four events
again), a much older number (a new connection) starts the rings afresh; tests/test_mpnetcombat.cpp. The temporary
event entities (bullet hits, explosions, script sounds, obituaries) are still played from the newest snapshot when it
arrives (`RemoteView::apply`), ahead of the drawn time by one snapshot interval, the clock's cover and the draw lag
(17 to 20 ms on an even path with 60 snapshots a second; a shot's impact is then shown that much before its sound
and flash, in a storm up to the cover plus the lag). The original checks them in the same routine as the rings.
openiw2 leaves them where they are for now: played from the drawn pair they would have to be collected from every
snapshot the pair passes (an event entity lives for a few snapshots and the pair can step over them in a long
frame), which the newest-snapshot path does not need.
The weapon's state changes add their events too, for every player (host, bots, network players): reload 0x96 / 0x97 on
entering the reload state (0x97 for a bullet weapon with an empty clip), 0x98 / 0x99 on entering the reload start / end
states of a segmented reload, 0xa1 on entering the rechamber state (the bolt of the bolt-action rifles after each shot),
0x9a at a raise, 0x9b at a put-away (only when clipOnly is 0 or the clip is not empty) and 0x9c at the switch to the
altWeapon (docs/spec/weapons.md; the same points where the own view plays the sounds of these events). They are player
state events, and the player state to entity state copy below passes every event outside its exclusion list, so the
other clients get them; the killcam's followed player state carries them as well (its archived ring). The listener plays
the plain fields of the event's weapon: reloadSound / reloadEmptySound, reloadStartSound, reloadEndSound, rechamberSound,
raiseSound, putawaySound, altSwitchSound, at the player for another player. For the followed client of a killcam the
event's entity is the player state's clientNum, so the cgame's own-view test (VAs in the patch 1.3 MP executable
0x4e09c9..0x4e09e7: snapshot flags 0xc00000 and entity = ps clientNum, the test the fire sound uses) holds: its reload
(0x4e0f82: reloadSoundPlayer, reloadEmptySoundPlayer, then the plain pair), reload from empty (0x4e0ffc, the same with
the empty one first), reload start / end (0x4e106f / 0x4e10bc) and rechamber (0x4e1338) take the player variant first
and fall back to the plain field, without a position; raise, put away and the alt switch have no player variant. Before, openiw2 sent only one reload event at the reload's
start and none of the others, so a followed kar98k's bolt and another player's bolt were silent.
The client plays each new event once: the shooter's weapon, the fire sound (positional), the compass ping and the
third-person fire animation. The fire event traces nothing (MP 0x4d70b0): the impacts come with the bullet hit events
below.

**Bullet hit events.** Every bullet that hits something makes a temporary event entity (eType 10 + the event, at the
impact point; the entity stays in the snapshots for the event's life, 1 s, like the other temporary events). VAs in the
1.3 Linux dedicated server and the patch 1.3 MP executable:
- Bullet_Fire (0x811fe90; every pass of a penetrating or passing bullet, every pellet of a spread weapon): sent when the
  trace ends before its full length (fraction < 1), the surface has no surface flag 4 and the hit entity is not a client
  (0x8120036..0x8120048). The event is 0xb5 for a weapon of weapon class `spread` (class 3, 0x8120065), else 0xb7 for a
  `rifleBullet` weapon, else 0xb6 (0x812006b..0x812008c). `eventParm` (+160) is the direction byte of the surface normal,
  the field at +216 the direction byte of the bullet's direction reflected off the normal, `surfaceType` (+136) the surface
  type (surface flags >> 20 & 0x1f, 7 when the hit entity has type 2, the body of a client, 0x8120110..0x812012c) and
  `otherEntityNum` (+116) the shooter's entity number, which is its client number.
- A hit on a client (the damage code, 0x80fb533..0x80fb6d2, after the god check, for a weapon of weapon type 0): two events,
  the same 0xb7 (`rifleBullet`) / 0xb6 as above with surface type 7, the damage's direction in both direction fields and
  the shooter, which the snapshot hides from the victim alone (the entity's client mask +0xf4 gets the victim's bit), and
  0xba (`rifleBullet`) / 0xb9 for the victim alone (the mask is all ones except the victim's bit).
  This code is the script method `finishPlayerDamage` (0x80fb170, docs/spec/mp.md "finishPlayerDamage"): the events exist
  only when the gametype's damage callback applies the damage, with the point, the direction, the weapon and the attacker
  the callback hands on (the event's shooter is the attacker's entity number, the world entity's without an attacker). A
  damage of 0 or less returns before them (0x80fb20a). The means of death is not looked at, so a melee hit with a bullet
  weapon in hand sends them as well. A bullet that hits a teammate while friendly fire is off therefore shows no flesh
  impact to anyone: the callback returns before the method (`tdm.gsc:278-280`), and before the attacker's hit marker
  (`tdm.gsc:343-344`).
- Direction bytes index the 162 unit vectors of the Quake III Arena `bytedirs` table (`byteToDir` / `dirToByte`,
  src/game/bytedirs.h); the client decodes them with MP 0x4268c0.
The client's handler (event table MP 0x4e1998, event - 0x8b): 0xb5, 0xb6 and 0xb7 go to 0x4d7ae0, 0xb9 and 0xba to 0x4d7be0;
0xb2 (tracer) and 0xb8 have no handler and print a warning, so the server never sends them. 0x4d7ae0 plays the impact sound of the
kind (0xb6 `bullet_small_<surface>`, 0xb7 `bullet_large_<surface>`, 0xb5 `bulletspray_small_<surface>`; the three sound tables
0x14eb624, 0x14eb680, 0x14eb6dc are filled by 0x4bf9b0 with the prefixes bullet_small, bulletspray_small, bullet_large), then the
effects of the impact table (docs/spec/effects.md "Bullet impacts"): the normal effect along the normal and the reflect effect
along the reflected direction, groups small (0xb6), large (0xb7) and shotgun (0xb5); on the flesh surface with `cg_blood` off only
`flesh_hit_noblood` along the normal (0x4d7b4d..0x4d7b67; unlike the single player handler this one does not space the blood by 330 ms). 0x4d7be0 plays the sound alone: 0xb9 from the small
table, any other (0xba) from the spray table, a choice 0x4d7be0 makes by comparing with 0xb7. Both end in 0x4d7a50 with the
shooter's entity number: when `cg_tracerChance` is above 0 and the shooter is not the first-person client itself, a tracer by
chance of that value from the shooter's `tag_flash` (the body's tag, 0x4d7930; else the entity's origin raised by 60, 40 for
a crouched and 11 for a prone body) to the impact, then the whiz-by of a bullet passing within 140 units of the view
(0x4d72e0; the same rule as the single player 0x4b79f0).
OpenIW2: `World::bulletImpact` records the events of a client's (bot's, host's) shots on anything but a client in
`MpState::bulletHits`, the `finishPlayerDamage` method the pair of a hit client (`World::mpClientHitEvents`, which also
plays the listen server's own part of it; before, the bullet's trace recorded the pair whatever the gametype did with
the damage, so a protected teammate bled). The network server (`WorldGame::pushBulletHit`) sends them as event entities
(at most 96 at a time, so that obituaries still find a free entity number), and the client's `RemoteView` plays them
once (`World::mpRemoteBulletHit`). The other players' impacts, tracers and blood therefore land where the server's
bullets did. The event entities of a network client's command are made when the command has run
(`WorldGame::clientThink`), as the original's bullet and damage code make theirs on the spot (the addresses above), and
not at the end of the game frame, where the events of the frame's own shooters (the host's player, bots, turrets) are
made: a snapshot between two game frames (section 10 "Snapshot rate") carries the player state the command left, hit
marker included, and before this the impacts of that command's bullets came up to two snapshots behind it. Killcam
spectators get none of the live events (the replay brings its own). TODO(spec): a map turret's bullet keeps the turret
as the source of its client-hit events, as of its other impacts (the clients start the tracer at the gun); the 1.3
method stores the attacker, and what its client draws for a gunner's event was not read.
The shooter's own shots are split in two (a 1.3 client predicts no impact and plays every event):
- an impact on the world is drawn by the prediction at the press, from the bullet of "Shot direction and spread"
  above, and the server's event for it is not played again (deliberate deviation: the impact does not wait for the
  round trip, and it would otherwise show twice);
- a hit on another player is the server's alone. The prediction draws and plays nothing at a player it hits
  (`World::firePredicted`; the bullet's tracer, sound and later passes are unchanged), and the server's client-hit
  event of the own shot is played when its snapshot arrives (`netgame::ownClientHit`: 0xb6 / 0xb7 with surface type
  7 and the same byte in both direction fields, which is how the damage code fills it). The gametype's damage
  callback sets the attacker's hit marker (`_damagefeedback.gsc:25`, the HUD element of `:14-21`) while the same
  command runs, so the blood and the marker come in one snapshot: no blood without a marker, and a predicted hit the
  server did not confirm shows neither. Before, the prediction drew the blood from its own trace and every own event
  was skipped, so the two hit tests could disagree in both directions.
The own mounted gun follows the same split: its predicted shots draw no flesh impact and the server's client-hit
events of that gun are played; while following (spectator, killcam) every shot is traced on the client as before.
Limits: an own bullet that hits a world surface of the flesh type square on makes an event `netgame::ownClientHit`
takes for a client hit (its impact is then drawn twice); the server sends at most 96 bullet events at a time, so under
heavy fire a marker can come without its blood, never the other way round.
Tests: tests/test_mpnetcombat.cpp (`ownShots`: a client run as iw2view runs one, on a server that reads its commands
as they come and sends it snapshots between the game frames; every snapshot whose events draw a flesh impact also
starts the hit marker, with the target in both lines of fire, in the client's alone and in the server's alone),
tests/test_mpweaponevents.cpp (a teammate with friendly fire off and on), tests/test_netshot.cpp,
tests/test_mpturretview.cpp (the own mounted gun: the gunner's traces draw no flesh impact and each client-hit event
of its gun draws one).

**Script sound events.** The script methods `playSound` (VA 0x5064c0 in the patch 1.3 MP executable, 0x8111d2c in the 1.3
Linux dedicated server) and `playSoundAsMaster` (0x506570, 0x8111d9c) read only their first argument, the alias name, and
resolve it to the sound's index (the byte of the sound configstring order, 0x811d668). Each makes a temporary event
entity (the entity allocator 0x811efc4; eType 10 + the event) at the current origin of the entity the method is called on
(the origin is truncated to whole units), with event 0xb3 (`playSound`) or 0xb4 (`playSoundAsMaster`), the server flag 8
set (broadcast: every client gets the entity, whatever its distance, as with the obituary) and the sound index in
`eventParm` (+160). The sound is therefore never tied to the receiving client: the speaker's own client, its team mates and
the enemy team all get the same event, and a dedicated server has nobody to play it. The client's handler (event table
MP 0x4e1998; 0xb3 at 0x4e18c3, 0xb4 at 0x4e18ed) takes the alias of that index from the sound table, looks it up
(0x42df80), picks one of its entries (0x42e6b0) and starts it (0x44d5d0) at the event entity's number and origin; the two
handlers differ in one flag of that call (TODO(spec): its effect; the shipped scripts use `playSound` only). The handler has
no test of the own player, so the speaker hears its own voice as well, at its own position.
OpenIW2: the script builtins record the call in `MpState::entitySounds` (alias, origin, master flag; at most 512 pending,
`World::mpTakeEntitySounds`), the network server (`WorldGame::pushEntitySound`) sends each as an event entity (the alias is
registered as a sound configstring first, so the first use of an alias reaches the clients with its name), and the client's
`RemoteView` plays each once, positionally and without a slot owner (`World::mpRemoteEntitySound`). A sound whose
configstring has not arrived yet is retried while the event is in the snapshots. The listen host plays the call itself,
as the local client of the same process. A recorded sound may be marked optional (the bots' battle chatter,
docs/spec/mp-bots.md "Battle chatter"): the server does not register a new name for it once fewer than 32 sound
configstrings would stay free, and sends no event then.
OpenIW2 extension: `time2` (+88) carries a variant stamp that every client uses to pick the alias entry (docs/spec/mp-hud.md
"Script sounds in the killcam"); a client ignores it as 0 from a 1.3 server, which leaves the field 0. `otherEntityNum` (+116)
carries the number + 1 of the client whose entity the sound was started on, or 1023 when it is not a client's; a 1.3 server
leaves the field 0 (the event entity is cleared when freed, lnxded 0x811ef1c, and the method writes only the event type and
`eventParm`, lnxded 0x8111d2c..0x8111d9b); a client uses it only to move that player's mouth (docs/spec/facial.md "OpenIW2 extra: MP talking faces").

**Movement events.** The server's player state to entity state copy (0x80e00d2..0x80e01b7, called with the player
state and the entity state) walks the player state's event ring from the last sequence it copied (ps +0xc8) to the
current one (ps +0xa4) and appends each event with its parameter to the entity's ring, except the events of the list at
0x815486c (0x8c..0x8f, the stance and mantle events, and 0xb9 / 0xba); then it stores the current sequence. So a player's
footsteps (1..0x45), jumps (0x46..0x5c), landings (0x5d..0x8a) and foliage sound (0x8b) travel in its entity events
like its weapon events. The cgame's event handler (MP 0x4e0980) tests whether the event belongs to the own player
(a first-person snapshot, flags 0xc00000, and the entity is the player state's clientNum, MP 0x4e09c9): the own player
gets the "_plr" sound families, any other entity the same families without "_plr" (step_run_ / step_walk_ /
step_prone_ / land_ by surface, gear_rattle_run / _walk, land_damage), started at that entity (MP 0x4c0470), with the same
cg_footsteps gate on the step sounds (game::playerEventSounds). openiw2: the server merges each command's movement events
and then its weapon events into the network client's entity ring (the client's own player-state ring keeps the weapon
events its prediction counts); the host's own player and the bots push theirs into their MP event ring; the listen
host plays every other player's movement events at that player, and the network client plays those of the snapshot
puppets. The same events run ClientEvents on the server (fall damage of a network client's hard landing).

**Client side.** The client keeps predicting its own weapon (view model, sounds, its own shots' impacts on the world)
and the movement with that weapon's state (aim, speed scale, spread); ammunition, health and every hit on a player
come from the snapshots.

## 14. Disconnects and the error dialog

VAs in the patch 1.3 MP executable unless noted; VAs in the 1.3 Linux dedicated server are marked "ded".

- Dropping a client (0x454750; ded 0x808f02e): the server queues the reliable server command `w "<reason>"` for that
  client. When PunkBuster is active and the reason is not a localization key it sends `w "<name>^7 <reason>" PB` instead. Reasons seen:
  `EXE_PLAYERKICKED` (kick / clientkick), `EXE_TIMEDOUT` (ded 0x809666b), `EXE_DISCONNECTED` (the client's own
  `disconnect`).
- Server end: quitting the server shuts it down with `EXE_SERVERQUIT` (ded 0x806126a), `killserver` with
  `EXE_SERVERKILLED` (ded 0x80969e6); every connected client gets the `w` command with that reason.
- Client, server command `w` (0x401710, letter 0x77): without an argument it raises a server-disconnect error with
  `EXE_SERVER_DISCONNECTED`; with `PB` as the third token the reason is formatted through
  `EXE_SERVERDISCONNECTREASON`; else the argument is localized and raised as a server-disconnect error.
- Client, connectionless `error` from the server it connects to (0x40ef41): a drop error with the text after the
  first line (`EXE_SERVERISFULL`, `GAME_INVALIDPASSWORD`, the protocol mismatch `EXE_SERVER_IS_DIFFERENT_VER`, ...).
- Error code handling (0x4324c0): the error text is kept, the client disconnects and the UI returns to the main menu;
  0x4320d0 fills the dvars `com_errorMessage` (the text) and `com_errorTitle`: the localized `MENU_NOTICE` for a
  server-disconnect error or when the text is one of the notice keys of the table at 0x5cef94
  (`EXE_SERVER_DISCONNECTED`, `EXE_DISCONNECTED`, `EXE_SERVERISFULL` and four console-only keys), otherwise
  `MENU_ERROR`. With a non-empty `com_errorMessage` the UI opens `error_popmenu` (ui/error.menu) over the main menu
  (0x4350f0 / 0x4324c0 via 0x53e600). The popup shows both dvars; its onClose runs `uiScript clearError`.
- Password: `ui_mp/password.menu` (opened by the join-server "password" button) edits the dvar `password`; the client
  sends it as the userinfo key `password`, which the game compares with `g_password` (docs/spec/dedicated.md
  section 5).

openiw2: the listen server's host leaving the level shuts the listen server down with `EXE_SERVERQUIT`
(`TODO(spec)`: the 1.3 reason for a host disconnect). The client's own timeout (CL_CheckTimeout 0x40f470 in the MP
executable) raises an ERR_DROP error (code 1, so the dialog title is `MENU_ERROR`: the key is not a notice key) with the
text `EXE_ERR_SERVER_TIMEOUT`, in two cases: connected (state 5 or more, skipped while both `cl_paused` and `sv_paused` are set) when no packet has come for
more than cl_timeout seconds on more than five checks in a row (the count restarts at 0 whenever the silence is shorter),
and while connecting (states 3 and 4, once a packet time exists) when the silence exceeds cl_connectTimeout seconds, at once
without the count. openiw2 shows the same key for a handshake or snapshot timeout. A client-side disconnect routine (0x40d5b0) raises
`EXE_DISCONNECTED_FROM_SERVER` with error code 3 (0x40d60e) while connected when 0x40bec0 answers yes (`TODO(spec)`: that
routine's callers and what 0x40bec0 tests). Other client failures of openiw2 (an illegible message, a malformed gamestate) fall back to
`EXE_DISCONNECTED_FROM_SERVER`; the original prints its own error text for them (`TODO(spec)`: the exact texts).
`clearError` empties `com_errorMessage` (`TODO(spec)`: its exact effect).

### Client-side use hint and obituary names

- A network client shows the cursor hint of the player state (hintType +0x598, hintStringIndex +0x59c into the hint
  string configstrings); it never searches its own copy of the map for usable entities, because the server's scripts
  may have removed them (the sd bomb triggers in other gametypes).
  A hintType above 4 is a weapon hint: the weapon number (weapon list configstring) + 4; the client shows that
  weapon's icon and, without a hint string, a weapon item's pickup prompt. Hint strings the scripts set after a
  client connected reach it as `d` configstring commands like the other name tables.
- The weapon hint's pickup prompt (when the hint has no string) is chosen each frame the hint is drawn (0x4c5c20 calls the chooser
  0x4c5a80 in the patch 1.3 MP executable), from the hinted weapon's definition and the player state of that frame (the chooser reads the globals 0x1513d18 and 0x1514198; the player state's base 0x1513c44 is inferred from the known field offsets +0xd4 weapon and +0x554 slot bytes that they match): a weapon of
  class item (9) or with an offhand class (+0x84 non-zero) gives `PLATFORM_PICKUPNEWWEAPON`; so does a primary or primaryb weapon
  (+0x80 of 1 or 2) while either primary slot byte of the player state (+0x554, bytes 1 and 2) is empty; otherwise the player
  state's current weapon (+0xd4) decides when it takes the hinted weapon's slot: it is the hinted weapon, no prompt, else
  `PLATFORM_SWAPWEAPONS`; with another slot, the slot byte of the hinted slot being the hinted weapon gives no prompt, else the
  swap. With no prompt the draw takes its icon-only path. The current weapon is the snapshot's, not the view model's: after a swap
  the player state already holds the new weapon while the old one is still being lowered, and the dropped weapon is hinted with
  the swap text at once. A hint held after the hint is gone (cg_hintFadeTime, 100 ms) belongs to the level that set it.
- An obituary event names the victim and the attacker by their client states (name and team), not by the player
  entities in the snapshot: a dead victim's entity may already be gone.
