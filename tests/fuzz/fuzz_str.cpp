// Fuzz target: localized string files (localizedstrings/*.str, docs/spec/localization.md) read through the VFS in two
// languages, the code-page conversions of the text, and the font file loader. The first byte picks the font (odd) or
// the string file (even).
#include "assets/font.h"
#include "fs/vfs.h"
#include "fuzz.h"
#include "tempdir.h"
#include "util/codepage.h"

#include <map>
#include <stdexcept>

using namespace iw2;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 0x40000) return 0;
    const std::string body(reinterpret_cast<const char*>(data + 1), size - 1);
    if (data[0] & 1) {
        try {
            assets::parseFont(std::span<const uint8_t>(data + 1, size - 1));
        } catch (const std::exception&) {
        }
        return 0;
    }
    fuzz::writeTree(std::map<std::string, std::string>{{"localizedstrings/fuzz.str", body}});
    fs::Vfs vfs;
    vfs.mountDirectory(fuzz::tempDir());
    for (const char* lang : {"english", "polish"}) {
        assets::Localization loc;
        loc.load(vfs, lang);
        loc.find("FUZZ_KEY");
        const int cp = util::codePageForLanguage(lang);
        util::utf8ToCodePage(util::codePageToUtf8(body, cp), cp);
    }
    return 0;
}

std::vector<std::string> iw2FuzzSeeds() {
    using namespace iw2::fuzz;
    std::string str = std::string("\0", 1) +
                      "VERSION \"1\"\nCONFIG \"x\"\nFILENOTES \"\"\n\nREFERENCE KEY\nLANG_ENGLISH \"Hello\"\nLANG_POLISH \"#same\"\n\n"
                      "REFERENCE  OTHER  \r\nLANG_ENGLISH \"a \\\"q\\\" b\"\nLANG_POLISH \"\xb1\xea\"\nENDMARKER\n";
    // Font: name offset, pixel height, glyph count, material offset, one 24-byte glyph, then the two strings.
    std::string font;
    put8(font, 1);
    put32(font, 40); put32(font, 16); put32(font, 1); put32(font, 46);
    put16(font, 'A'); font += std::string(22, '\x02');
    font += std::string("fonts\0mtl\0", 10);
    return {str, font};
}
