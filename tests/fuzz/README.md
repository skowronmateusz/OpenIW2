# Fuzz targets

libFuzzer targets for the code that reads untrusted or external input. Each `fuzz_<name>.cpp` defines
`LLVMFuzzerTestOneInput` and `iw2FuzzSeeds()`, a few small inputs the target builds itself. No game file is ever part of
a seed or a regression input.

| Target | What it reads |
| --- | --- |
| `msg` | bit message reader and the Huffman coder (round trip checked) |
| `delta` | delta-coded player, entity and client states, field lists, user commands |
| `netchan` | netchan sequencing and fragment reassembly, server and client side |
| `oob` | connectionless requests on the server (getinfo, getstatus, getchallenge, connect) and the LAN browser's info / status replies |
| `client` | a game client connected to a fake server: handshake answers, gamestate, configstrings, server commands, snapshots |
| `server` | a server with a fake game and a fake client: connectionless packets, client commands, user commands |
| `zip` | `.iwd` (ZIP) archives and the VFS over them |
| `d3dbsp` | `.d3dbsp` maps: lumps, entities, the collision world and traces, lightmap triangles |
| `xmodel` | xmodel, xmodelparts and xmodelsurfs files and the poses built from them |
| `xanim` | xanim files and sampling them |
| `material` | material files |
| `iwi` | `.iwi` images and their decoders |
| `soundalias` | sound alias `.csv` tables, volume-mod groups, fall-off curves, `.wav` |
| `str` | localized string files (two languages), code-page conversion, font files |
| `menu` | `.menu` files with the preprocessor, menu lists, opening the menus |
| `console` | dedicated-server console text (`exec`, `set`, `map_rotate`, rcon ...) and profile config files |
| `gsc` | GSC tokenizer, parser, compiler and VM on a small script, then a save and load of its state |
| `savegame` | savegame header and body, the script state stream |

The network targets run on the in-process network (`MemoryUdp`, `src/net/udp.h`); the client and server targets wrap a
fuzzed message body the way a peer does (netchan, scrambling, Huffman, `tests/fuzz/netpeer.h`), so the parsers behind them
are reached. Their inputs are records: a type byte, a 16-bit length and the bytes (see each file's header).

## Builds

- Every build: `fuzz_<name>` is a replay program, and the test `fuzz_<name>` runs it over the target's seeds and its
  committed regression inputs in `tests/fuzz/regress/<name>/*.hex` (inputs that once crashed or hung, all synthetic, kept
  as hex text: `xxd -p`; the replay program, `smoke.sh` and `tools/fuzz.sh` turn them back into bytes).
- `-DIW2_FUZZ=ON`: the targets link against libFuzzer, every library gets the coverage instrumentation, and ASan and UBSan
  are on unless `IW2_SANITIZE` says otherwise. Apple clang has no libFuzzer; use Homebrew's LLVM (`brew install llvm`,
  tested with clang 23):

```bash
cmake -S . -B build-fuzz -G Ninja -DIW2_FUZZ=ON -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON \
  -DCMAKE_C_COMPILER="$(brew --prefix llvm)/bin/clang" -DCMAKE_CXX_COMPILER="$(brew --prefix llvm)/bin/clang++"
cmake --build build-fuzz
ctest --test-dir build-fuzz -L fuzz          # smoke run: IW2_FUZZ_SMOKE_SECONDS (60) per target
```

The `fuzz` label exists only in that build; there `ctest -LE fuzz` runs the rest. The smoke run keeps its corpus and any
crash under `build-fuzz/fuzz-smoke/<name>/`.

## Long runs

`tools/fuzz.sh` runs the targets for longer and keeps the corpora and crashes in a folder outside the repository
(`-d <dir>` or `IW2_FUZZ_DIR`):

```bash
tools/fuzz.sh -d <fuzz folder> -t 1800 -j 4 client server oob    # 30 minutes each, four at a time
tools/fuzz.sh -d <fuzz folder> -g -t 600                          # every target; -g adds game files from $IW2_MAIN as seeds
```

With `-g` the corpus may hold game data: it stays in the fuzz folder. A crash found that way is reduced to a small
synthetic input (or rebuilt by hand) before it goes into `tests/fuzz/regress/`.

## A crash

1. Reproduce: `build-fuzz/fuzz_<name> <crash file>` (or the replay program of an ASan build).
2. Fix the code; where the behaviour is the original's, the fix follows docs/spec.
3. Add the input (minimized: `fuzz_<name> -minimize_crash=1 -runs=10000 <file>`) as hex,
   `xxd -p <file> > tests/fuzz/regress/<name>/<short-name>.hex`, when it contains no game data, and a unit test of the
   behaviour where it makes sense.
