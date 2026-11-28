#include "vdp.h"

#include <cstring>

namespace snr {

void Vdp::reset() {
    std::memset(vram, 0, sizeof vram);
    std::memset(cram, 0, sizeof cram);
    std::memset(vsram, 0, sizeof vsram);
    std::memset(reg_, 0, sizeof reg_);
    pending_ = fillPending_ = vblank_ = vintPending_ = hintPending_ = false;
    code_ = 0;
    addr_ = 0;
    hcounter_ = 0;
    line_ = 0;
    portWrites_ = dmaCount_ = 0;
}

void Vdp::startLine(int line) {
    line_ = line;
    if (line == 0) vblank_ = false;
    if (line == kActiveLines) vblank_ = true;
    // The H-int counter counts down on the active lines (and the first blank line) and is
    // reloaded from register 10 everywhere else.
    if (line <= kActiveLines) {
        if (--hcounter_ < 0) {
            hcounter_ = reg_[10];
            hintPending_ = true;
        }
    } else {
        hcounter_ = reg_[10];
    }
}

int Vdp::irqLevel() const {
    if (vintPending_ && (reg_[1] & 0x20)) return 6;
    if (hintPending_ && (reg_[0] & 0x10)) return 4;
    return 0;
}

void Vdp::acknowledge(int level) {
    if (level == 6) vintPending_ = false;
    else if (level == 4) hintPending_ = false;
}

uint16_t Vdp::readControl() {
    pending_ = false;
    uint16_t s = 0x3400 | 0x0200;  // fixed bits, FIFO empty
    if (vintPending_) s |= 0x0080;
    if (vblank_ || !displayEnabled()) s |= 0x0008;
    return s;
}

uint16_t Vdp::hvCounter(int cycleInLine, int cyclesPerLine) const {
    int v = line_ <= 0xEA ? line_ : line_ - 6;  // NTSC V28 jumps from $EA to $E5
    int h = cycleInLine * 0x100 / cyclesPerLine;
    h = h < 0xB7 ? h : (h - 0xB7 + 0xE4) & 0xFF;  // H40 jumps from $B6 to $E4
    return uint16_t((v & 0xFF) << 8 | (h & 0xFF));
}

void Vdp::writeControl(uint16_t v) {
    ++portWrites_;
    if (pending_) {
        pending_ = false;
        addr_ = uint16_t((addr_ & 0x3FFF) | ((v & 3) << 14));
        code_ = uint8_t((code_ & 0x03) | ((v >> 2) & 0x3C));
        if ((code_ & 0x20) && (reg_[1] & 0x10)) runDma();
        return;
    }
    if ((v & 0xC000) == 0x8000) {
        int r = (v >> 8) & 0x1F;
        if (r < 24) reg_[r] = uint8_t(v);
        return;
    }
    pending_ = true;
    code_ = uint8_t((code_ & 0x3C) | (v >> 14));
    addr_ = uint16_t((addr_ & 0xC000) | (v & 0x3FFF));
}

void Vdp::writeTarget(uint16_t v) {
    switch (code_ & 0x0F) {
        case 0x1: {  // VRAM; an odd address stores the word byte-swapped
            uint16_t w = (addr_ & 1) ? uint16_t(v >> 8 | v << 8) : v;
            vram[addr_ & 0xFFFE] = uint8_t(w >> 8);
            vram[(addr_ & 0xFFFE) + 1] = uint8_t(w);
            break;
        }
        case 0x3: cram[(addr_ >> 1) & 0x3F] = v & 0x0EEE; break;
        case 0x5: {
            int i = (addr_ >> 1) & 0x3F;
            if (i < 40) vsram[i] = v & 0x07FF;
            break;
        }
        default: break;  // a read code: the write is ignored
    }
    addr_ = uint16_t(addr_ + reg_[15]);
}

void Vdp::writeData(uint16_t v) {
    ++portWrites_;
    pending_ = false;
    if (fillPending_) {
        fillPending_ = false;
        uint32_t len = reg_[19] | reg_[20] << 8;
        if (len == 0) len = 0x10000;
        writeTarget(v);
        for (uint32_t i = 0; i < len; ++i) {
            if ((code_ & 0x0F) == 0x1) {
                vram[addr_ ^ 1] = uint8_t(v >> 8);
                addr_ = uint16_t(addr_ + reg_[15]);
            } else {
                writeTarget(v);
            }
        }
        reg_[19] = reg_[20] = 0;
        code_ &= ~0x20;
        return;
    }
    writeTarget(v);
}

uint16_t Vdp::readData() {
    pending_ = false;
    uint16_t v = 0;
    switch (code_ & 0x0F) {
        case 0x0: v = uint16_t(vram[addr_ & 0xFFFE] << 8 | vram[(addr_ & 0xFFFE) + 1]); break;
        case 0x8: v = cram[(addr_ >> 1) & 0x3F]; break;
        case 0x4: {
            int i = (addr_ >> 1) & 0x3F;
            v = i < 40 ? vsram[i] : 0;
            break;
        }
        default: break;
    }
    addr_ = uint16_t(addr_ + reg_[15]);
    return v;
}

void Vdp::runDma() {
    ++dmaCount_;
    uint32_t len = reg_[19] | reg_[20] << 8;
    if (len == 0) len = 0x10000;
    switch (reg_[23] >> 6) {
        case 0:
        case 1: {  // 68000 memory -> VRAM/CRAM/VSRAM
            uint32_t high = uint32_t(reg_[23] & 0x7F) << 17;
            uint32_t low = reg_[21] | reg_[22] << 8;  // word address, wraps inside 128 KB
            // A transfer from Word RAM is one word late: the first word written is stale and the
            // last source word is never read. The game compensates for it.
            bool wordRam = (high | low << 1) >= 0x200000 && (high | low << 1) < 0x240000;
            for (uint32_t i = 0; i < len; ++i) {
                uint32_t w = (low + i - (wordRam ? 1 : 0)) & 0xFFFF;
                writeTarget(dmaRead ? dmaRead(high | w << 1) : 0);
            }
            uint32_t end = (low + len) & 0xFFFF;
            reg_[21] = uint8_t(end);
            reg_[22] = uint8_t(end >> 8);
            reg_[19] = reg_[20] = 0;
            code_ &= ~0x20;
            break;
        }
        case 2:  // fill: waits for the data port write that supplies the value
            fillPending_ = true;
            break;
        case 3: {  // VRAM copy
            uint16_t src = uint16_t(reg_[21] | reg_[22] << 8);
            for (uint32_t i = 0; i < len; ++i) {
                vram[addr_] = vram[src];
                src = uint16_t(src + 1);
                addr_ = uint16_t(addr_ + reg_[15]);
            }
            reg_[21] = uint8_t(src);
            reg_[22] = uint8_t(src >> 8);
            reg_[19] = reg_[20] = 0;
            code_ &= ~0x20;
            break;
        }
    }
}

}  // namespace snr
