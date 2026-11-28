#include "test.h"

#include "../core/src/machine/vdp.h"

#include <cstdint>

using snr::Vdp;

namespace {
uint16_t vramWord(const Vdp& v, uint32_t a) { return uint16_t(v.vram[a] << 8 | v.vram[a + 1]); }
// Control-port command words for "write VRAM/CRAM at address", optionally with DMA (CD5).
void setWrite(Vdp& v, uint32_t code, uint32_t addr) {
    v.writeControl(uint16_t((code & 3) << 14 | (addr & 0x3FFF)));
    v.writeControl(uint16_t((code & 0x3C) << 2 | addr >> 14));
}
}  // namespace

TEST(vdp_ports_dma_and_status) {
    Vdp v;
    v.reset();
    v.writeControl(0x8F02);  // auto-increment 2
    setWrite(v, 1, 0xC000);
    v.writeData(0x1234);
    v.writeData(0xABCD);
    CHECK_EQ(vramWord(v, 0xC000), uint16_t(0x1234));
    CHECK_EQ(vramWord(v, 0xC002), uint16_t(0xABCD));
    setWrite(v, 3, 0x0002);  // CRAM entry 1
    v.writeData(0x0EEE);
    CHECK_EQ(v.cram[1], uint16_t(0x0EEE));

    // Status: display off reads as V-blank; FIFO empty.
    CHECK((v.readControl() & 0x0208) == 0x0208);

    // 68000 -> VRAM DMA of 3 words from $FF1000.
    v.dmaRead = [](uint32_t a) { return uint16_t(a & 0xFFFF); };
    v.writeControl(0x8154);  // display on, DMA on, mode 5
    v.writeControl(0x9303);  // length 3 words
    v.writeControl(0x9400);
    v.writeControl(0x9500 | ((0xFF1000 >> 1) & 0xFF));
    v.writeControl(0x9600 | ((0xFF1000 >> 9) & 0xFF));
    v.writeControl(0x9700 | ((0xFF1000 >> 17) & 0x7F));
    setWrite(v, 0x21, 0x0100);
    CHECK_EQ(vramWord(v, 0x0100), uint16_t(0x1000));
    CHECK_EQ(vramWord(v, 0x0104), uint16_t(0x1004));
    CHECK_EQ(v.dmaCount(), uint64_t(1));

    // From Word RAM the transfer is one word late.
    v.writeControl(0x9303);
    v.writeControl(0x9400);
    v.writeControl(0x9500 | ((0x200010 >> 1) & 0xFF));
    v.writeControl(0x9600 | ((0x200010 >> 9) & 0xFF));
    v.writeControl(0x9700 | ((0x200010 >> 17) & 0x7F));
    setWrite(v, 0x21, 0x0200);
    CHECK_EQ(vramWord(v, 0x0200), uint16_t(0x000E));
    CHECK_EQ(vramWord(v, 0x0204), uint16_t(0x0012));

    // VRAM fill: the first word is written normally, then 4 bytes of $AA.
    v.writeControl(0x9304);
    v.writeControl(0x9400);
    v.writeControl(0x9780);
    v.writeControl(0x8F01);
    setWrite(v, 0x21, 0x0300);
    v.writeData(0xAA00);
    CHECK_EQ(v.vram[0x0300], uint8_t(0xAA));
    CHECK_EQ(v.vram[0x0303], uint8_t(0xAA));
    CHECK_EQ(v.vram[0x0302], uint8_t(0xAA));
    CHECK_EQ(v.vram[0x0305], uint8_t(0xAA));  // each fill byte goes to address ^ 1

    // V-int: pending after V-blank starts and is raised; level 6 only when enabled (reg 1 bit 5).
    v.startLine(Vdp::kActiveLines);
    v.raiseVint();
    CHECK_EQ(v.irqLevel(), 0);
    v.writeControl(0x8174);
    CHECK_EQ(v.irqLevel(), 6);
    CHECK((v.readControl() & 0x0088) == 0x0088);
    v.acknowledge(6);
    CHECK_EQ(v.irqLevel(), 0);
}

TEST(vdp_draws_planes_sprites_and_window) {
    Vdp v;
    v.reset();
    // H40, plane A at $C000, B at $E000, sprites at $F000, H-scroll at $FC00, 64x32 planes.
    for (uint16_t r : {0x8C81, 0x8230, 0x8407, 0x8578, 0x8D3F, 0x9001, 0x8700, 0x8F02, 0x8144}) v.writeControl(r);
    // Tile 1: all colour 1. Tile 2: left half colour 2, right half transparent.
    for (int i = 0; i < 32; ++i) v.vram[32 + i] = 0x11;
    for (int row = 0; row < 8; ++row) { v.vram[64 + row * 4] = 0x22; v.vram[65 + row * 4] = 0x22; }
    v.cram[1] = 0x000E;                    // palette 0 colour 1: red
    v.cram[2] = 0x00E0;                    // palette 0 colour 2: green
    v.cram[0x10 + 1] = 0x0E00;             // palette 1 colour 1: blue
    // Plane B cell (0,0) = tile 1 palette 0; plane A cell (1,0) = tile 2 palette 0, high priority.
    v.vram[0xE000] = 0x00; v.vram[0xE001] = 0x01;
    v.vram[0xC002] = 0x80; v.vram[0xC003] = 0x02;
    // Sprite 0: 1x1 cell at screen (4, 0), tile 1 palette 1, low priority, no link.
    uint8_t spr[8] = {0x00, 0x80, 0x00, 0x00, 0x20, 0x01, 0x00, 0x84};
    for (int i = 0; i < 8; ++i) v.vram[0xF000 + i] = spr[i];

    uint32_t line[Vdp::kMaxWidth];
    v.renderLine(0, line);
    CHECK_EQ(v.lineWidth(), 320);
    CHECK_EQ(line[0], 0xFFFF0000u);        // plane B, red (level 7 of 7 = 255)
    CHECK_EQ(line[4], 0xFF0000FFu);        // low-priority sprite over plane B: blue
    CHECK_EQ(line[8], 0xFF00FF00u);        // high-priority plane A over the sprite: green
    CHECK_EQ(line[11], 0xFF00FF00u);
    CHECK_EQ(line[12], 0xFF000000u);       // plane A transparent, sprite ended at 11, plane B empty
    CHECK_EQ(line[20], 0xFF000000u);       // nothing: background colour 0 (black)

    // Horizontal scroll of plane B by 8 pixels moves the red cell right.
    v.vram[0xFC02] = 0x00; v.vram[0xFC03] = 0x08;
    v.renderLine(0, line);
    CHECK_EQ(line[0], 0xFF000000u);
    CHECK_EQ(line[4], 0xFF0000FFu);        // the sprite at 4-11 is not scrolled
    CHECK_EQ(line[13], 0xFFFF0000u);       // plane B's red cell is now at 8-15
    CHECK_EQ(line[15], 0xFFFF0000u);

    // Window over the top 8 lines replaces plane A (window table at $B000: cell 0 = tile 1, palette 1).
    v.writeControl(0x832C);
    v.writeControl(0x9201);
    v.vram[0xB000] = 0x20; v.vram[0xB001] = 0x01;
    v.renderLine(0, line);
    CHECK_EQ(line[0], 0xFF0000FFu);        // window tile 1 in palette 1: blue

    // Display off: background colour everywhere.
    v.writeControl(0x8104);
    v.renderLine(0, line);
    CHECK_EQ(line[100], 0xFF000000u);
}
