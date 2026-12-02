// Entry points of the fuzz targets (tests/fuzz/README.md).
// With libFuzzer (-DIW2_FUZZ=ON): IW2_FUZZ_WRITE_SEEDS=<dir> writes the target's seeds there and exits.
// Without it: a replay program for the regression tests: every seed of the target, then each file, or every file of each
// directory named on the command line, is run once through LLVMFuzzerTestOneInput. `--write-seeds <dir>` writes the seeds.
#include "fuzz.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

namespace {

int writeSeeds(const char* dir) {
    std::filesystem::create_directories(dir);
    int i = 0;
    for (const std::string& s : iw2FuzzSeeds()) {
        char name[32];
        std::snprintf(name, sizeof name, "seed-%03d", i++);
        std::ofstream(std::filesystem::path(dir) / name, std::ios::binary).write(s.data(), static_cast<std::streamsize>(s.size()));
    }
    return 0;
}

} // namespace

#ifdef IW2_LIBFUZZER
extern "C" int LLVMFuzzerInitialize(int*, char***) {
    if (const char* dir = std::getenv("IW2_FUZZ_WRITE_SEEDS")) std::exit(writeSeeds(dir));
    return 0;
}
#else
namespace {
// A regression input is kept as hex text (`xxd -p`; whitespace ignored), any other file is taken as it is.
std::string fromHex(const std::string& text) {
    std::string out, digits;
    for (const char c : text)
        if (std::isxdigit(static_cast<unsigned char>(c))) digits.push_back(c);
    for (size_t i = 0; i + 1 < digits.size(); i += 2) out.push_back(static_cast<char>(std::stoi(digits.substr(i, 2), nullptr, 16)));
    return out;
}

size_t runFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (p.extension() == ".hex") data = fromHex(data);
    LLVMFuzzerTestOneInput(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    return 1;
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--write-seeds") return writeSeeds(argv[2]);
    size_t runs = 0;
    for (const std::string& s : iw2FuzzSeeds()) {
        LLVMFuzzerTestOneInput(reinterpret_cast<const uint8_t*>(s.data()), s.size());
        ++runs;
    }
    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path p(argv[i]);
        if (std::filesystem::is_directory(p)) {
            for (const auto& e : std::filesystem::directory_iterator(p))
                if (e.is_regular_file()) runs += runFile(e.path());
        } else if (std::filesystem::exists(p)) {
            runs += runFile(p);
        }
    }
    std::printf("fuzz replay: %zu inputs ok\n", runs);
    return 0;
}
#endif
