// Konami Justifier light gun in control port 2 (the blue gun; the pink second gun reads as not
// connected).
//
// How it talks to the console (as documented by emulator authors, e.g. Genesis Plus GX):
// - The console drives TH and TR as outputs. With TH high the port reads $30 (gun detection).
// - With TH low: D0 = trigger, D1 = start (0 = pressed), D4-D6 read high, D2-D3 low.
// - TR selects the gun: low = blue, high = pink.
// - Position: when the gun sees the beam pass its spot, it pulses the port's /HL line. With /HL
//   enabled in the port's control register (bit 7) that raises the VDP's external interrupt
//   (level 2, if register 11 bit 3 allows it) and latches the HV counter, which the game reads.
// - A shot that sees no light (aimed off the screen) reloads in light gun games.
#pragma once

#include <cstdint>

namespace snr {

struct Justifier {
    bool connected = false;
    bool onScreen = false;  // aimed at the picture (sees the beam once per frame)
    int x = 0, y = 0;       // picture pixel: 0 .. width-1 (256 or 320), 0 .. 223
    bool trigger = false, start = false;

    // Pin levels the gun drives back, given the output pin levels the console sets (data & ctrl).
    uint8_t read(uint8_t outputs) const {
        if (outputs & 0x40) return 0x30;   // TH high: detection
        if (outputs & 0x20) return 0x73;   // pink gun selected: not connected, nothing pressed
        return uint8_t(0x70 | (trigger ? 0 : 0x01) | (start ? 0 : 0x02));
    }
    static bool blueSelected(uint8_t outputs) { return !(outputs & 0x20); }

    // HV counter value at the aimed pixel: V = line, H = pixel / 2 (both modes, inside the
    // picture: the H counter's jumps happen in the borders).
    uint16_t hvAt() const { return uint16_t((y & 0xFF) << 8 | ((x >> 1) & 0xFF)); }
};

}  // namespace snr
