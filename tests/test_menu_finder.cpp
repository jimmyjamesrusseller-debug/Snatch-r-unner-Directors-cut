#include "test.h"

#include "../core/src/machine/menu_finder.h"

#include <vector>

using snr::MenuFinder;

// A made-up game: $FF1234 is a 5-item vertical menu cursor (wraps), $FF2000 a frame timer,
// $FF3000 a byte that follows any D-pad press (not the cursor: it also moves on left/right).
TEST(menu_finder_finds_the_cursor) {
    MenuFinder f;
    std::vector<uint8_t> ram(0x10000, 0), other(0x100, 0);
    f.setRegions({{"main", 0xFF0000, ram.data(), ram.size()}, {"sub", 0, other.data(), other.size()}});
    uint8_t pad = 0;
    auto run = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            f.frame(pad);
            other[0x40] = uint8_t(other[0x40] + 3);  // a timer in the second region
            ram[0x2000]++;
            static uint8_t last = 0;
            uint8_t edge = uint8_t(pad & ~last);
            last = pad;
            if (edge & 0x02) ram[0x1234] = uint8_t((ram[0x1234] + 1) % 5);
            if (edge & 0x01) ram[0x1234] = uint8_t((ram[0x1234] + 4) % 5);
            if (edge & 0x0F) ram[0x3000] = uint8_t(ram[0x3000] + 1);
        }
    };
    const uint8_t presses[] = {0x02, 0x02, 0x02, 0x01, 0x02, 0x02, 0x01, 0x01, 0x02, 0x08, 0x04, 0x02, 0x02};
    for (uint8_t p : presses) {
        pad = p;
        run(5);
        pad = 0;
        run(40);
    }
    CHECK_EQ(f.moves(true), 11);
    CHECK_EQ(f.moves(false), 2);
    auto best = f.best(0, 3);
    CHECK(!best.empty());
    if (!best.empty()) CHECK_EQ(best[0].where, std::string("main $FF1234"));
    for (auto& c : best) CHECK(c.where != "main $FF2000" && c.where != "sub $000040");  // timers
    auto any = f.best(2, 3);
    CHECK(!any.empty());
    std::string s = f.describe();
    CHECK(s.find("up/down, 11 moves:\n    main $FF1234=") != std::string::npos);
}
