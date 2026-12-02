// Fuzz target: the GSC tokenizer, parser, compiler and VM (docs/spec/gsc.md, docs/spec/gsc-vm.md) on a small script.
// The input is the script maps/fuzz.gsc; its main() runs for a few frames (loop guard by count, not time), and the VM
// state is saved and loaded again.
#include "fuzz.h"
#include "gschost.h"
#include "script/parser.h"

#include <stdexcept>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 0x8000) return 0;
    const std::string text(reinterpret_cast<const char*>(data), size);
    try {
        iw2::script::parseScript(text, "fuzz.gsc");
    } catch (const std::exception&) {
        return 0;
    }
    iw2::fuzz::GscHost h;
    h.files["maps/fuzz.gsc"] = text;
    h.files["maps/other.gsc"] = "f() { return 1; }\n";
    try {
        h.vm.loadFile("maps/fuzz");
        h.vm.start("maps/fuzz", "main");
        h.run(8);
        const auto state = h.save();
        iw2::fuzz::GscHost h2;
        h2.files = h.files;
        h2.vm.loadFile("maps/fuzz");
        h2.load(state.data(), state.size());
        h2.run(2);
    } catch (const std::exception&) {
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    return {
        iw2::fuzz::kSampleScript,
        "#include maps\\other;\n#using_animtree(\"generic_human\");\nmain()\n{\n    x = %fuzz_anim;\n    a = f();\n"
        "    /# println(\"dev\"); #/\n    b = \"str\" + 1.5 + (1, 2, 3);\n    c = a ? b : undefined;\n"
        "    level.x[\"a\"][2] = 1 << 3 | 4 & ~1;\n    thread maps\\other::f();\n    return;\n}\n",
        "main() { for (;;) {} }\n",
        "main() { main(); }\n",
    };
}
