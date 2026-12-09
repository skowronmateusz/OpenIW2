// The sound end notify of playsound / playsoundasmaster (docs/spec/sound.md "Battle chatter notify", 0x4d80b0, 0x4da7e0): one
// request per entity, the third argument, the early notify of a replaced request and the script error. Needs IW2_MAIN.
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "game/savestate.h"
#include "game/world.h"

using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

int main() {
    const char* main = std::getenv("IW2_MAIN");
    if (!main) {
        std::cout << "soundnotify: IW2_MAIN not set, skipped\n";
        return 0;
    }
    namespace fsys = std::filesystem;
    const fsys::path dir = fsys::temp_directory_path() / ("iw2_test_soundnotify_" + std::to_string(::getpid()));
    fsys::remove_all(dir);
    fsys::create_directories(dir / "maps");
    std::ofstream(dir / "maps" / "iw2test_soundnotify.gsc") << R"(
count_one()
{
	self endon("t_stop");
	for (;;)
	{
		self waittill("t_one");
		level.t_n_one++;
		level.t_at_one = gettime() - level.t_start;
	}
}

count_two()
{
	self endon("t_stop");
	for (;;)
	{
		self waittill("t_two");
		level.t_n_two++;
		level.t_at_two = gettime() - level.t_start;
	}
}

begin()
{
	self notify("t_stop");
	level.t_n_one = 0;
	level.t_n_two = 0;
	level.t_at_one = -1;
	level.t_at_two = -1;
	level.t_after = 0;
	level.t_start = gettime();
	self thread count_one();
	self thread count_two();
}

both(master)
{
	self begin();
	if (master)
		self playsoundasmaster("iw2test_a", "t_one", true);
	else
		self playsound("iw2test_a", "t_one", true);
	wait 0.5;
	if (master)
		self playsoundasmaster("iw2test_b", "t_two", true);
	else
		self playsound("iw2test_b", "t_two", true);
	level.t_after = 1;
}

second(firstFlag, secondFlag)
{
	self begin();
	if (firstFlag)
		self playsound("iw2test_a", "t_one", true);
	else
		self playsound("iw2test_a", "t_one");
	wait 0.5;
	if (secondFlag)
		self playsound("iw2test_b", "t_two", true);
	else
		self playsound("iw2test_b", "t_two");
	level.t_after = 1;
}

plain()
{
	self begin();
	self playsound("iw2test_a", "t_one");
	wait 0.5;
	self playsound("iw2test_b");
	level.t_after = 1;
}

single()
{
	self begin();
	self playsound("iw2test_a", "t_one");
	level.t_after = 1;
}
)";
    iw2::fs::Vfs vfs;
    vfs.mountDirectory(main);
    vfs.mountDirectory(dir);
    World world(vfs, "toujane");
    world.start();
    for (int i = 0; i < 5; ++i) world.frame();
    Entity* actor = nullptr;
    for (const auto& e : world.entities())
        if (e->isActor && e->obj->get("health").isNumber() && e->obj->get("health").asInt() > 0) {
            actor = e.get();
            break;
        }
    CHECK(actor != nullptr);
    if (!actor) return 1;
    // Every sound of this test lasts 2 s.
    int playedA = 0, playedB = 0;
    world.playSound = [&](const std::string& alias, const Vec3*, float* duration, int) {
        if (alias == "iw2test_a") ++playedA;
        if (alias == "iw2test_b") ++playedB;
        if (duration) *duration = alias.rfind("iw2test_", 0) == 0 ? 2.0f : 0.0f;
        return 1;
    };
    using iw2::script::Value;
    auto level = [&](const char* arr, const char* key) { return world.vm().level()->get(std::string(arr) + "_" + key).asInt(); };
    auto after = [&] { return world.vm().level()->get("t_after").asInt(); };
    auto errorsWith = [&](const std::string& text) {
        int n = 0;
        for (const std::string& e : world.vm().errors())
            if (e.find(text) != std::string::npos) ++n;
        return n;
    };
    auto run = [&](const char* fn, std::vector<Value> args, int frames) {
        world.vm().start("maps/iw2test_soundnotify.gsc", fn, std::move(args), Value(actor->obj));
        for (int i = 0; i < frames; ++i) world.frame();
    };
    const std::string err = "issued a second playsound with notification string before the first finished";

    // One request: the notify comes when the sound ends.
    run("single", {}, 60);
    CHECK(level("t_n", "one") == 1);
    CHECK(level("t_at", "one") >= 2000 && level("t_at", "one") <= 2050);
    CHECK(after() == 1);

    // Both requests may be interrupted (battle chatter): the second one makes the first notify at once and takes its place.
    for (int master = 0; master < 2; ++master) {
        const int a0 = playedA, b0 = playedB;
        run("both", {Value(master)}, 80);
        CHECK(playedA == a0 + 1 && playedB == b0 + 1);
        CHECK(level("t_n", "one") == 1);                                         // once, and not again at 2000 ms
        CHECK(level("t_at", "one") >= 500 && level("t_at", "one") <= 550);       // at the second playsound
        CHECK(level("t_n", "two") == 1);
        CHECK(level("t_at", "two") >= 2500 && level("t_at", "two") <= 2550);     // when the second sound ends
        CHECK(after() == 1);
        CHECK(errorsWith(err) == 0);
    }

    // Unless both carry the flag, the second request is a script error: the first notifies at once, the thread ends, the new
    // request is not stored (its sound was started), and the old one stays and notifies again when its sound ends.
    const bool flags[3][2] = {{false, false}, {true, false}, {false, true}};
    int errors = 0;
    for (const auto& f : flags) {
        const int b0 = playedB;
        run("second", {Value(int(f[0])), Value(int(f[1]))}, 80);
        CHECK(errorsWith(err) == ++errors);
        CHECK(after() == 0);
        CHECK(playedB == b0 + 1);
        CHECK(level("t_n", "one") == 2);
        CHECK(level("t_at", "one") >= 2000 && level("t_at", "one") <= 2050);
        CHECK(level("t_n", "two") == 0);
    }
    if (errors == errorsWith(err) && errors > 0) {
        // The message names the entity, both notify strings and both aliases.
        std::string last;
        for (const std::string& e : world.vm().errors())
            if (e.find(err) != std::string::npos) last = e;
        CHECK(last.find("on entity " + std::to_string(actor->number)) != std::string::npos);
        CHECK(last.find("old string t_one alias iw2test_a at time") != std::string::npos);
        CHECK(last.find("new string t_two alias iw2test_b at time") != std::string::npos);
    }

    // A playsound without a notify does not touch the request.
    run("plain", {}, 80);
    CHECK(errorsWith(err) == errors);
    CHECK(after() == 1);
    CHECK(level("t_n", "one") == 1);
    CHECK(level("t_at", "one") >= 2000 && level("t_at", "one") <= 2050);

    // The request is part of a savegame (format 20).
    run("both", {Value(0)}, 15); // 750 ms in: "two" is pending until 2500 ms
    CHECK(level("t_n", "two") == 0);
    {
        SaveRequest req;
        req.name = "soundnotify";
        req.description = "soundnotify";
        LoadedSave ls;
        const std::string perr = parseSaveFile(buildSaveFile(world, req), ls);
        CHECK(perr.empty());
        if (perr.empty()) {
            World b(vfs, "toujane");
            b.prepareStart();
            restoreSave(b, ls);
            CHECK(world.stateDigest() == b.stateDigest());
            auto blevel = [&](const char* arr, const char* key) { return b.vm().level()->get(std::string(arr) + "_" + key).asInt(); };
            for (int i = 0; i < 30; ++i) b.frame(); // 2250 ms
            CHECK(blevel("t_n", "two") == 0);
            for (int i = 0; i < 30; ++i) b.frame();
            CHECK(blevel("t_n", "two") == 1);
            CHECK(blevel("t_at", "two") >= 2500 && blevel("t_at", "two") <= 2550);
            CHECK(blevel("t_n", "one") == 1);
        }
    }

    fsys::remove_all(dir);
    std::cout << (failures ? "soundnotify: FAILED\n" : "soundnotify: ok\n");
    return failures ? 1 : 0;
}
