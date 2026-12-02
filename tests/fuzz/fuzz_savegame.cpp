// Fuzz target: the savegame reader (docs/spec/savegame.md): the .svg header checks and body inflation, and the openiw2
// state stream (object table, VM threads and waits) loaded into a VM running a sample script. The first byte picks a
// whole save file (odd) or a raw state stream (even).
#include "fuzz.h"
#include "game/savestate.h"
#include "gschost.h"

#include <stdexcept>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 0x40000) return 0;
    std::vector<uint8_t> state;
    if (data[0] & 1) {
        iw2::game::LoadedSave save;
        if (!iw2::game::parseSaveFile(std::vector<uint8_t>(data + 1, data + size), save).empty()) return 0;
        state = save.body;
    } else {
        state.assign(data + 1, data + size);
    }
    iw2::fuzz::GscHost h;
    h.files["maps/fuzz.gsc"] = iw2::fuzz::kSampleScript;
    try {
        h.vm.loadFile("maps/fuzz");
        h.load(state.data(), state.size());
        h.run(4);
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    // The state of the sample script after a few frames (threads waiting on notifies and timers).
    std::vector<std::string> seeds;
    for (int frames : {0, 1, 3}) {
        iw2::fuzz::GscHost h;
        h.files["maps/fuzz.gsc"] = iw2::fuzz::kSampleScript;
        h.vm.loadFile("maps/fuzz");
        h.vm.start("maps/fuzz", "main");
        h.run(frames);
        const auto s = h.save();
        seeds.push_back(std::string(1, '\0') + std::string(s.begin(), s.end()));
    }
    return seeds;
}
