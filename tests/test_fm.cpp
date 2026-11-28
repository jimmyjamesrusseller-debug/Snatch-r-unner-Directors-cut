#include "test.h"

#include "../core/src/machine/fm.h"

#include <cstdint>
#include <cstdlib>
#include <vector>

using snr::Fm;

namespace {
void reg(Fm& fm, uint8_t r, uint8_t v, uint64_t& now) {
    fm.write(0, r, now);
    fm.write(1, v, now);
    now += 32;
}
}  // namespace

TEST(fm_plays_a_note_and_runs_timer_a) {
    Fm fm;
    uint64_t now = 0;
    // Channel 1: algorithm 7 (all operators audible), loud, fast attack, both speakers.
    reg(fm, 0xB0, 0x07, now);
    reg(fm, 0xB4, 0xC0, now);
    for (uint8_t op : {0x00, 0x04, 0x08, 0x0C}) {
        reg(fm, uint8_t(0x30 + op), 0x01, now);  // MUL 1
        reg(fm, uint8_t(0x40 + op), 0x00, now);  // TL 0 (loudest)
        reg(fm, uint8_t(0x50 + op), 0x1F, now);  // AR 31
    }
    reg(fm, 0xA4, 0x22, now);  // block 4, ~440 Hz
    reg(fm, 0xA0, 0x69, now);
    reg(fm, 0x28, 0xF0, now);  // key on, all operators

    std::vector<int16_t> out;
    now += Fm::kCyclesPerSample * 2000;
    fm.run(now, out);
    CHECK(out.size() >= 4000);
    int peak = 0;
    for (int16_t s : out) peak = std::max(peak, std::abs(int(s)));
    CHECK(peak > 1000);

    // Timer A: load the longest period below the maximum and enable its flag.
    reg(fm, 0x24, 0xFF, now);
    reg(fm, 0x25, 0x03, now);  // N = 1023: fires after one timer tick
    reg(fm, 0x27, 0x05, now);  // load A, flag A on overflow
    CHECK_EQ(fm.read(0, now) & 0x01, 0);
    now += Fm::kCyclesPerSample * 8;
    CHECK_EQ(fm.read(0, now) & 0x01, 1);
    reg(fm, 0x27, 0x15, now);  // reset flag A
    CHECK_EQ(fm.read(0, now) & 0x01, 0);
}
