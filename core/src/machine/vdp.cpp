#include "vdp.h"

#include <cstring>

namespace snr {

void Vdp::reset() {
    std::memset(vram, 0, sizeof vram);
    std::memset(cram, 0, sizeof cram);
    std::memset(vsram, 0, sizeof vsram);
    std::memset(reg_, 0, sizeof reg_);
    pending_ = fillPending_ = vblank_ = vintPending_ = hintPending_ = extPending_ = latchRequest_ = false;
    hvLatch_ = 0;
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
    if (extPending_ && (reg_[11] & 0x08)) return 2;
    return 0;
}

void Vdp::acknowledge(int level) {
    if (level == 6) vintPending_ = false;
    else if (level == 4) hintPending_ = false;
    else if (level == 2) extPending_ = false;
}

uint16_t Vdp::readControl() {
    pending_ = false;
    uint16_t s = 0x3400 | 0x0200;  // fixed bits, FIFO empty
    if (vintPending_) s |= 0x0080;
    if (vblank_ || !displayEnabled()) s |= 0x0008;
    return s;
}

uint16_t Vdp::hvCounter(int cycleInLine, int cyclesPerLine) const {
    if (hvLatch_ && (reg_[1] & 0x04)) return uint16_t(hvLatch_);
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
        if (r < 24) {
            if (r == 0) {
                if (!(v & 0x02)) hvLatch_ = 0;                     // HV counter runs freely again
                else if (!(reg_[0] & 0x02)) latchRequest_ = true;  // freeze it now
            }
            reg_[r] = uint8_t(v);
            if (regWritten) regWritten(r, uint8_t(v));
        }
        return;
    }
    pending_ = true;
    code_ = uint8_t((code_ & 0x3C) | (v >> 14));
    addr_ = uint16_t((addr_ & 0xC000) | (v & 0x3FFF));
}

void Vdp::writeTarget(uint16_t v) {
    if (line_ < kActiveLines && displayEnabled()) {
        int t = (code_ & 0x0F) == 1 ? 0 : (code_ & 0x0F) == 3 ? 1 : (code_ & 0x0F) == 5 ? 2 : -1;
        if (t >= 0) ++activeWrites[t];
    }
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

// ------------------------------------------------------------------------------------------
// Drawing. Each layer is drawn into a line of bytes: bit 7 = priority, bits 5-4 = palette,
// bits 3-0 = colour (0 = transparent). The priority bit is kept even for transparent pixels,
// since shadow/highlight looks at the planes' priority whether or not they draw.

namespace snr {
namespace {

// Mega Drive DAC levels for the 3-bit colour components, then shadow (half) and highlight.
constexpr uint8_t kLevel[8] = {0, 52, 87, 116, 144, 172, 206, 255};

uint32_t rgb(uint16_t c, int intensity) {  // intensity: 0 shadow, 1 normal, 2 highlight
    uint32_t out = 0xFF000000u;
    for (int i = 0; i < 3; ++i) {
        int v = kLevel[(c >> (1 + 4 * i)) & 7];
        if (intensity == 0) v /= 2;
        else if (intensity == 2) v = 128 + v / 2;
        out |= uint32_t(v) << (16 - 8 * i);
    }
    return out;
}

constexpr int kPlaneCells[4] = {32, 64, 32, 128};  // 2 is invalid; treated as 32

}  // namespace

bool Vdp::inWindow(int x, int line) const {
    int vp = (reg_[18] & 0x1F) * 8;
    if ((reg_[18] & 0x80) ? line >= vp : line < vp) return true;
    int hp = (reg_[17] & 0x1F) * 16;
    return (reg_[17] & 0x80) ? x >= hp : x < hp;
}

void Vdp::renderPlane(bool planeA, int line, int width, uint8_t* out) const {
    bool h40 = reg_[12] & 0x01;
    int wCells = kPlaneCells[reg_[16] & 3];
    int hCells = kPlaneCells[(reg_[16] >> 4) & 3];
    if (wCells * hCells > 4096) hCells = 4096 / wCells;  // 128x128 does not fit; the VDP wraps
    uint32_t base = planeA ? uint32_t(reg_[2] & 0x38) << 10 : uint32_t(reg_[4] & 0x07) << 13;

    uint32_t hsBase = uint32_t(reg_[13] & 0x3F) << 10;
    int hsLine = 0;
    switch (reg_[11] & 3) {
        case 0: hsLine = 0; break;
        case 1: hsLine = line & 7; break;
        case 2: hsLine = line & ~7; break;
        case 3: hsLine = line; break;
    }
    int hs = vramWord(hsBase + uint32_t(hsLine) * 4 + (planeA ? 0 : 2)) & 0x3FF;
    bool columnVs = reg_[11] & 0x04;
    uint32_t wBase = uint32_t(reg_[3] & (h40 ? 0x3C : 0x3E)) << 10;
    int wWidth = h40 ? 64 : 32;
    int wpx = wCells * 8, hpx = hCells * 8;

    for (int x = 0; x < width; ++x) {
        uint16_t entry;
        int tx, ty;
        if (planeA && inWindow(x, line)) {  // the window replaces plane A and does not scroll
            entry = vramWord(wBase + uint32_t((line >> 3) * wWidth + (x >> 3)) * 2);
            tx = x & 7;
            ty = line & 7;
        } else {
            int vs = columnVs ? vsram[((x >> 4) * 2 + (planeA ? 0 : 1)) % 40] : vsram[planeA ? 0 : 1];
            int py = (line + vs) & (hpx - 1);
            int px = (x - hs) & (wpx - 1);
            entry = vramWord(base + uint32_t((py >> 3) * wCells + (px >> 3)) * 2);
            tx = px & 7;
            ty = py & 7;
        }
        if (entry & 0x0800) tx = 7 - tx;
        if (entry & 0x1000) ty = 7 - ty;
        uint8_t b = vram[((entry & 0x7FF) * 32u + uint32_t(ty) * 4 + uint32_t(tx >> 1)) & 0xFFFF];
        uint8_t c = (tx & 1) ? (b & 0x0F) : (b >> 4);
        out[x] = uint8_t((entry & 0x8000 ? 0x80 : 0) | ((entry >> 9) & 0x30) | c);
    }
}

void Vdp::renderSprites(int line, int width, uint8_t* out) const {
    bool h40 = reg_[12] & 0x01;
    uint32_t sat = uint32_t(reg_[5] & (h40 ? 0x7E : 0x7F)) << 9;
    int maxSprites = h40 ? 80 : 64, perLine = h40 ? 20 : 16, pixelBudget = h40 ? 320 : 256;

    struct Hit { int x, sy, w, h; uint16_t attr; };
    Hit hits[20];
    int count = 0;
    int idx = 0;
    for (int n = 0; n < maxSprites; ++n) {
        uint32_t e = sat + uint32_t(idx) * 8;
        int y = vramWord(e) & 0x1FF;  // 9 bits outside double-resolution interlace
        uint8_t size = vram[(e + 2) & 0xFFFF];
        int link = vram[(e + 3) & 0xFFFF] & 0x7F;
        int w = ((size >> 2) & 3) + 1, h = (size & 3) + 1;
        int sy = line + 128 - y;
        if (sy >= 0 && sy < h * 8) {
            if (count == perLine) break;
            hits[count++] = {int(vramWord(e + 6) & 0x1FF), sy, w, h, vramWord(e + 4)};
        }
        if (link == 0 || link >= maxSprites) break;
        idx = link;
    }

    for (int i = 0; i < count && pixelBudget > 0; ++i) {
        const Hit& s = hits[i];
        if (s.x == 0 && i > 0) break;  // an x = 0 sprite hides the rest of the line's sprites
        int pixels = s.w * 8;
        bool hflip = s.attr & 0x0800, vflip = s.attr & 0x1000;
        int ty = vflip ? s.h * 8 - 1 - s.sy : s.sy;
        for (int px = 0; px < pixels && pixelBudget > 0; ++px, --pixelBudget) {
            int sx = s.x - 128 + px;
            if (sx < 0 || sx >= width || (out[sx] & 0x0F)) continue;  // the first sprite wins
            int col = hflip ? s.w - 1 - px / 8 : px / 8;
            int tx = hflip ? 7 - (px & 7) : (px & 7);
            uint32_t tile = (s.attr & 0x7FF) + uint32_t(col * s.h + (ty >> 3));
            uint8_t b = vram[(tile * 32 + uint32_t(ty & 7) * 4 + uint32_t(tx >> 1)) & 0xFFFF];
            uint8_t c = (tx & 1) ? (b & 0x0F) : (b >> 4);
            if (c) out[sx] = uint8_t((s.attr & 0x8000 ? 0x80 : 0) | ((s.attr >> 9) & 0x30) | c);
        }
    }
}

void Vdp::renderLine(int line, uint32_t* out) {
    int width = lineWidth();
    uint32_t bgColor = rgb(cram[reg_[7] & 0x3F], 1);
    for (int x = width; x < kMaxWidth; ++x) out[x] = 0xFF000000u;
    if (!displayEnabled()) {
        for (int x = 0; x < width; ++x) out[x] = bgColor;
        return;
    }
    uint8_t a[kMaxWidth], b[kMaxWidth], s[kMaxWidth] = {};
    renderPlane(false, line, width, b);
    renderPlane(true, line, width, a);
    renderSprites(line, width, s);
    bool shadowHighlight = reg_[12] & 0x08;
    bool blankLeft = reg_[0] & 0x20;

    for (int x = 0; x < width; ++x) {
        if (blankLeft && x < 8) { out[x] = bgColor; continue; }
        uint8_t pa = a[x], pb = b[x], ps = s[x];
        // Front to back: high-priority sprite, A, B, then low-priority sprite, A, B.
        uint8_t pix = 0;
        bool isSprite = false;
        if ((ps & 0x80) && (ps & 0x0F)) { pix = ps; isSprite = true; }
        else if ((pa & 0x80) && (pa & 0x0F)) pix = pa;
        else if ((pb & 0x80) && (pb & 0x0F)) pix = pb;
        else if (ps & 0x0F) { pix = ps; isSprite = true; }
        else if (pa & 0x0F) pix = pa;
        else if (pb & 0x0F) pix = pb;
        uint8_t index = pix ? (pix & 0x3F) : (reg_[7] & 0x3F);
        if (!shadowHighlight) { out[x] = rgb(cram[index], 1); continue; }

        // Shadow/highlight: the picture is shadowed unless a plane has priority here.
        int intensity = ((pa | pb) & 0x80) ? 1 : 0;
        if (isSprite && (pix & 0x30) == 0x30 && ((pix & 0x0F) == 14 || (pix & 0x0F) == 15)) {
            // Palette 3 colours 14 and 15 are operators on what is underneath, not colours.
            bool highlight = (pix & 0x0F) == 14;
            uint8_t under = 0;
            if ((pa & 0x80) && (pa & 0x0F)) under = pa;
            else if ((pb & 0x80) && (pb & 0x0F)) under = pb;
            else if (pa & 0x0F) under = pa;
            else if (pb & 0x0F) under = pb;
            index = under ? (under & 0x3F) : (reg_[7] & 0x3F);
            intensity = highlight ? intensity + 1 : 0;
        } else if (isSprite && (pix & 0x80)) {
            intensity = 1;
        }
        out[x] = rgb(cram[index], intensity);
    }
}

}  // namespace snr
