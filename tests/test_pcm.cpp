#include "test.h"

#include "../core/src/machine/pcm.h"

#include <cstdint>
#include <vector>

using snr::Pcm;

namespace {
void selectChannel(Pcm& p, int ch) { p.write(7, uint8_t(0xC0 | ch)); }  // sounding on, MOD = channel
void selectBank(Pcm& p, int bank) { p.write(7, uint8_t(0x80 | bank)); }
uint32_t readPosition(const Pcm& p, int ch) { return uint32_t(p.read(0x10 + 2 * ch) | p.read(0x11 + 2 * ch) << 8); }
}  // namespace

TEST(pcm_plays_loops_and_reports_positions) {
    Pcm p;
    p.reset();
    // Wave RAM bank 1 ($1000-$1FFF): 8 samples of +16, then a loop marker.
    selectBank(p, 1);
    for (int i = 0; i < 8; ++i) p.write(0x1000 + i, 0x90);
    p.write(0x1008, 0xFF);
    CHECK_EQ(p.read(0x1003), uint8_t(0x90));

    selectChannel(p, 2);
    p.write(0, 0xFF);    // ENV
    p.write(1, 0x11);    // PAN: L = R = 1
    p.write(2, 0x00);    // FD = $0800: one sample per step
    p.write(3, 0x08);
    p.write(4, 0x02);    // LS = $1002
    p.write(5, 0x10);
    p.write(6, 0x10);    // ST = $1000
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1000));

    p.write(8, uint8_t(~0x04));  // channel 2 on
    CHECK_EQ(p.channelsOn(), uint8_t(0x04));
    std::vector<int16_t> out;
    p.run(5, &out);
    CHECK_EQ(out.size(), size_t(10));
    // +16 * ENV 255 * PAN 1 >> 5 = 127, both sides.
    CHECK_EQ(out[0], int16_t(127));
    CHECK_EQ(out[1], int16_t(127));
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1005));

    // Positions $1005-$1007 play, $1008 is the marker: back to LS ($1002).
    p.run(4, &out);
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1002));
    p.run(1, &out);
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1003));

    // Turning the channel off holds it at its start address and silences it.
    p.write(8, 0xFF);
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1000));
    out.clear();
    p.run(3, &out);
    CHECK_EQ(out[4], int16_t(0));
    CHECK_EQ(readPosition(p, 2), uint32_t(0x1000));

    // Negative samples: bit 7 clear. (-16 * 255 >> 5 rounds down to -128.)
    p.write(0x1000, 0x10);  // bank 1 is still selected
    p.write(8, uint8_t(~0x04));
    out.clear();
    p.run(1, &out);
    CHECK_EQ(out[0], int16_t(-128));

    // The chip's master switch (CTRL bit 7) mutes the chip; play positions hold.
    p.write(7, 0x02);  // bank 2, sounding off
    out.clear();
    p.run(2, &out);
    CHECK_EQ(out.size(), size_t(4));
    CHECK_EQ(out[2], int16_t(0));
}
