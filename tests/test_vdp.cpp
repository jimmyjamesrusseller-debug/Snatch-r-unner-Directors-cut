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
