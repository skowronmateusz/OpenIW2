// A small GSC host shared by the script and savegame fuzz targets: one VM with the core built-ins, a deterministic loop
// guard, print / spawnstruct, and script files served from memory.
#pragma once

#include "script/builtins_core.h"
#include "script/stateio.h"
#include "script/vm.h"

#include <map>
#include <string>
#include <unordered_map>

namespace iw2::fuzz {

struct GscHost {
    std::map<std::string, std::string> files;
    script::VM vm{[this](const std::string& p) -> std::optional<std::string> {
        auto it = files.find(p);
        if (it == files.end()) return std::nullopt;
        return it->second;
    }};
    GscHost() {
        vm.setDeveloperScript([] { return true; });
        vm.setLoopGuardIterations(20000);
        script::registerCoreBuiltins(vm, 1);
        vm.registerBuiltin("spawnstruct", [this](script::CallContext&) { return script::Value(vm.newObject("struct")); });
        vm.registerBuiltin("print", [](script::CallContext&) { return script::Value(); });
    }
    // Runs `frames` server frames of 50 ms.
    void run(int frames) {
        int64_t now = 0;
        for (int i = 0; i < frames; ++i) {
            now += 50;
            if (i % 2 == 0) vm.notify(vm.level(), "go", {script::Value(int32_t(i))});
            vm.runFrame(now);
        }
    }
    std::vector<uint8_t> save() {
        script::ObjectTable t;
        t.writeFunction = [this](script::StateWriter& w, int f) { vm.writeFunctionName(w, f); };
        vm.collectState(t);
        script::StateWriter w;
        t.write(w);
        vm.saveState(w, t);
        return w.bytes;
    }
    void load(const uint8_t* data, size_t size) {
        script::StateReader r(data, size);
        script::ObjectTable t;
        t.readFunction = [this](script::StateReader& sr) { return vm.readFunctionName(sr); };
        std::unordered_map<uint64_t, script::ObjectPtr> live;
        live[vm.level()->id] = vm.level();
        t.read(r, live, [this](const std::string& kind, uint64_t id) { return vm.newObjectWithId(kind, id); });
        vm.loadState(r, t);
    }
};

// A script that uses the language broadly: threads, waits, notifies, endon, arrays, structs, strings, switch, pointers.
inline const char* kSampleScript = R"(
main()
{
    level.count = 0;
    level thread waiter();
    s = spawnstruct();
    s.name = "fuzz";
    arr = [];
    for (i = 0; i < 5; i++)
        arr[arr.size] = i * 2;
    arr["key"] = s;
    f = ::helper;
    level.result = [[f]](arr.size, "x");
    switch (level.result)
    {
    case 6: level.count++; break;
    default: break;
    }
    while (level.count < 3)
    {
        level waittill("go", n);
        level.count += 1;
        wait 0.05;
    }
    level notify("done");
}

waiter()
{
    level endon("done");
    for (;;)
    {
        level waittill("go");
        println("go " + level.count);
        waittillframeend;
    }
}

helper(a, b)
{
    if (isdefined(b) && b == "x")
        return a + 1;
    return (a, 2, 3)[0];
}
)";

} // namespace iw2::fuzz
