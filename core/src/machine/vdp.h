// Mega Drive VDP: registers, VRAM/CRAM/VSRAM, the two ports, DMA, status, interrupts, and
// drawing one scanline at a time (planes A and B, window, sprites, shadow/highlight).
#pragma once

#include <cstdint>
#include <functional>

namespace snr {

class Vdp {
public:
    static constexpr int kLines = 262;        // NTSC
    static constexpr int kActiveLines = 224;  // V28 mode

    void reset();

    // Ports, as seen by the main CPU at $C00000-$C0000F (word access).
    uint16_t readData();
    void writeData(uint16_t v);
    uint16_t readControl();
    void writeControl(uint16_t v);
    uint16_t hvCounter(int cycleInLine, int cyclesPerLine) const;

    // Called by the machine at the start of each scanline.
    void startLine(int line);
    // Called when the V-blank interrupt is raised (a little after V-blank starts).
    void raiseVint() { vintPending_ = true; }

    // A light gun pulled the TH line of a control port: the external interrupt (level 2, when
    // register 11 bit 3 enables it).
    void raiseExternal() { extPending_ = true; }
    // Latched HV counter: 0 = free running; else bit 16 = latched by the game's choice (register 0
    // bit 1), bit 17 = latched by a light gun only (cleared again on other lines), low 16 bits =
    // the value. While latched, the HV counter port returns the value (mode 5).
    void setHvLatch(uint32_t v) { hvLatch_ = v; }
    uint32_t hvLatch() const { return hvLatch_; }
    // True once after register 0 bit 1 was switched on: the machine then latches the HV counter
    // at that moment (the VDP does not know the time within the line).
    bool takeLatchRequest() { bool r = latchRequest_; latchRequest_ = false; return r; }

    // Highest interrupt level the VDP is asserting (6 = V-int, 4 = H-int, 2 = external, 0 = none).
    int irqLevel() const;
    void acknowledge(int level);

    bool displayEnabled() const { return reg_[1] & 0x40; }

    // Draws one active line into out (kMaxWidth pixels, 0xAARRGGBB) with the current registers.
    // Call it at the start of the line, so changes made in the previous line's H-int apply.
    static constexpr int kMaxWidth = 320;
    void renderLine(int line, uint32_t* out);
    int lineWidth() const { return (reg_[12] & 0x01) ? 320 : 256; }
    uint8_t reg(int i) const { return reg_[i & 31]; }
    uint64_t portWrites() const { return portWrites_; }
    uint64_t dmaCount() const { return dmaCount_; }

    // Reads a word from the main CPU's address space for 68000 -> VDP DMA.
    std::function<uint16_t(uint32_t)> dmaRead;
    // Called after a register write (for reports).
    std::function<void(int reg, uint8_t v)> regWritten;
    // Data port writes made while the picture is being drawn (active lines, display on), by
    // target: VRAM, CRAM, VSRAM. For reports; the machine clears them.
    uint32_t activeWrites[3] = {};

    uint8_t vram[0x10000] = {};
    uint16_t cram[64] = {};
    uint16_t vsram[40] = {};

    template <class S>
    void state(S& s) {
        s.bytes(vram, sizeof vram);
        s.bytes(cram, sizeof cram);
        s.bytes(vsram, sizeof vsram);
        s.bytes(reg_, sizeof reg_);
        s.pod(pending_); s.pod(code_); s.pod(addr_); s.pod(fillPending_); s.pod(vblank_);
        s.pod(vintPending_); s.pod(hintPending_); s.pod(extPending_); s.pod(latchRequest_);
        s.pod(hvLatch_); s.pod(hcounter_); s.pod(line_); s.pod(portWrites_); s.pod(dmaCount_);
        s.bytes(activeWrites, sizeof activeWrites);
    }

private:
    void writeTarget(uint16_t v);
    uint16_t vramWord(uint32_t a) const { a &= 0xFFFE; return uint16_t(vram[a] << 8 | vram[a + 1]); }
    void renderPlane(bool planeA, int line, int width, uint8_t* out) const;
    void renderSprites(int line, int width, uint8_t* out) const;
    bool inWindow(int x, int line) const;
    void runDma();

    uint8_t reg_[32] = {};
    bool pending_ = false;      // first half of a two-word command was written
    uint8_t code_ = 0;          // CD5-CD0
    uint16_t addr_ = 0;
    bool fillPending_ = false;  // DMA fill waits for the next data port write
    bool vblank_ = false;
    bool vintPending_ = false;
    bool hintPending_ = false;
    bool extPending_ = false;
    bool latchRequest_ = false;
    uint32_t hvLatch_ = 0;
    int hcounter_ = 0;
    int line_ = 0;
    uint64_t portWrites_ = 0;
    uint64_t dmaCount_ = 0;
};

}  // namespace snr
