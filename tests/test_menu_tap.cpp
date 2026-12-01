#include "test.h"

#include "snr/menu_tap.h"

#include <vector>

using snr::MenuTap;

namespace {

// A 256-wide black screen with a 4-item menu (8-line rows from line 160) and a blue bar on one
// row, with white "text" at the left of every row.
struct Screen {
    static constexpr int W = 256, H = 224, kTop = 160, kRow = 8;
    std::vector<uint32_t> px = std::vector<uint32_t>(size_t(320) * H, 0xFF000000);
    void draw(int item) {
        std::fill(px.begin(), px.end(), 0xFF000000);
        for (int y = 0; y < 60; ++y)  // a busy picture on top
            for (int x = 0; x < W; ++x) px[size_t(y) * 320 + x] = 0xFF000000 | uint32_t(x * 7 + y * 13);
        for (int r = 0; r < 4; ++r)
            for (int y = kTop + r * kRow; y < kTop + (r + 1) * kRow; ++y) {
                if (r == item)
                    for (int x = 16; x < 240; ++x) px[size_t(y) * 320 + x] = 0xFF4040F0;
                for (int x = 16; x < 48; x += 2) px[size_t(y) * 320 + x] = 0xFFFFFFFF;
            }
    }
};

// Runs frames like a game: a fresh Up/Down press moves the cursor (clamped), A picks it.
struct Game {
    Screen s;
    int item = 1, picked = -1, presses = 0;
    uint8_t last = 0;
    void frame(uint8_t pad) {
        uint8_t fresh = pad & ~last;
        last = pad;
        if (fresh & MenuTap::kDown && item < 3) ++item, ++presses;
        if (fresh & MenuTap::kUp && item > 0) --item, ++presses;
        if (fresh & MenuTap::kA) picked = item;
        s.draw(item);
    }
};

int run(MenuTap& t, Game& g, int frames = 300) {
    g.s.draw(g.item);
    for (int i = 0; i < frames && (t.busy() || i == 0); ++i)
        g.frame(t.step(g.s.px.data(), Screen::W, Screen::H, 320));
    return g.picked;
}

}  // namespace

TEST(menu_tap_finds_the_bar) {
    Screen s;
    s.draw(2);
    auto bar = MenuTap::findBar(s.px.data(), Screen::W, Screen::H, 320, 0);
    CHECK(bar.found);
    CHECK_EQ(bar.top, 176);
    CHECK_EQ(bar.height, 8);
}

TEST(menu_tap_moves_down_and_picks) {
    MenuTap t;
    Game g;
    t.tap(30, 186);  // the text of item 3 (POSSESSIONS)
    CHECK_EQ(run(t, g), 3);
    CHECK_EQ(g.presses, 2);
}

TEST(menu_tap_moves_up_and_picks) {
    MenuTap t;
    Game g;
    g.item = 3;
    t.tap(100, 161);  // item 0 (EXIT)
    CHECK_EQ(run(t, g), 0);
    CHECK_EQ(g.presses, 3);
}

TEST(menu_tap_on_the_bar_presses_a) {
    MenuTap t;
    Game g;
    t.tap(200, 170);
    CHECK_EQ(run(t, g), 1);
    CHECK_EQ(g.presses, 0);
}

TEST(menu_tap_past_the_end_gives_up) {
    MenuTap t;
    Game g;
    t.tap(30, 210);  // below the last item: the bar stops at item 3, nothing is picked
    CHECK_EQ(run(t, g), -1);
    CHECK_EQ(g.item, 3);
}

TEST(menu_tap_without_a_bar_presses_a) {
    MenuTap t;
    std::vector<uint32_t> black(size_t(320) * 224, 0xFF000000);
    t.tap(100, 100);
    CHECK_EQ(t.step(black.data(), 256, 224, 320), MenuTap::kA);
}
