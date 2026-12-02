// Fuzz target: the sound alias tables (docs/spec/sound.md): soundaliases/*.csv, the volume-mod groups file and the
// fall-off curves, read through the VFS. The input is a list of records (type, u16 length, bytes): 0 a .csv, 1 a
// .vfcurve, 2 volumemodgroups.def, 3 a .wav (parsed directly).
#include "audio/sound.h"
#include "fs/vfs.h"
#include "fuzz.h"
#include "tempdir.h"

#include <map>
#include <random>
#include <stdexcept>

using namespace iw2;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x40000) return 0;
    std::map<std::string, std::string> files;
    fuzz::Input in(data, size);
    for (int i = 0; !in.empty(); ++i) {
        const int type = in.u8() % 4;
        std::string body = in.bytes(in.u16());
        if (type == 3) {
            try {
                audio::parseWav(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(body.data()), body.size()));
            } catch (const std::exception&) {
            }
            continue;
        }
        const std::string name = type == 0 ? "soundaliases/a" + std::to_string(i) + ".csv"
                                 : type == 1 ? "soundaliases/c" + std::to_string(i) + ".vfcurve"
                                             : std::string("soundaliases/volumemodgroups.def");
        files[name] = std::move(body);
    }
    fuzz::writeTree(files);
    fs::Vfs vfs;
    vfs.mountDirectory(fuzz::tempDir());
    audio::SoundAliases aliases;
    aliases.loadLevel(vfs, "mp_fuzz", "all_mp");
    std::mt19937 rng(1);
    for (const char* n : {"fuzz", "weap_fire", "a", ""}) aliases.pick(n, rng);
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::string s;
    // The columns in an order of our own (the loader finds them by the header row).
    putRecord(s, 0,
              "# comment\nname,vol_max,file,loop,dist_max,reverb,channel,vol_min,startdelay,pitch_max,type,subtitle,"
              "dist_min,masterslave,pitch_min,vol_mod,loadspec,volumefalloffcurve,lfe percentage,secondaryaliasname\n"
              "fuzz,1,fuzz/a.wav,looping,2000,fulldrylevel,auto,0.5,50,1.1,streamed,SUB_X,100,master,0.9,grp,,c1,0.5,other\n"
              "fuzz,,\"fuzz/b,c.wav\",,,,,1,,,loaded,,,0.5,,,mp_fuzz menu,,,\nfuzz2,,x.wav,,,,,,,,,,,,,,all_mp,,,\n");
    putRecord(s, 1, "SNDCURVE 3\n0 1\n0.5 0.4\n1 0\n");
    putRecord(s, 2, "VOLUMEMODGROUPS\n// comment\ngrp 0.5\n");
    std::string wav = "RIFF";
    put32(wav, 36 + 4);
    wav += "WAVEfmt ";
    put32(wav, 16); put16(wav, 1); put16(wav, 1); put32(wav, 22050); put32(wav, 44100); put16(wav, 2); put16(wav, 16);
    wav += "data";
    put32(wav, 4);
    put32(wav, 0x7fff8000u);
    putRecord(s, 3, wav);
    return {s};
}
