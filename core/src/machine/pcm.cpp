#include "pcm.h"

#include <algorithm>
#include <cstdio>

namespace snr {

void Pcm::reset() {
    std::fill(ram_.begin(), ram_.end(), uint8_t(0));
    for (Channel& c : chan_) c = Channel{};
    bank_ = index_ = on_ = 0;
    enabled_ = false;
}

uint8_t Pcm::read(uint32_t reg) const {
    reg &= 0x1FFF;
    if (reg >= 0x1000) return ram_[(size_t(bank_) << 12) | (reg & 0xFFF)];
    if (reg >= 0x10 && reg < 0x20) {
        // Play position of channel (reg >> 1) & 7: even address = low byte, odd = high byte.
        uint32_t pos = chan_[(reg >> 1) & 7].addr >> 11;
        return uint8_t((reg & 1) ? pos >> 8 : pos);
    }
    return 0xFF;
}

void Pcm::write(uint32_t reg, uint8_t v) {
    reg &= 0x1FFF;
    if (reg >= 0x1000) {
        ram_[(size_t(bank_) << 12) | (reg & 0xFFF)] = v;
        return;
    }
    Channel& c = chan_[index_];
    switch (reg) {
        case 0: c.env = v; break;
        case 1: c.pan = v; break;
        case 2: c.fd = uint16_t((c.fd & 0xFF00) | v); break;
        case 3: c.fd = uint16_t((c.fd & 0x00FF) | v << 8); break;
        case 4: c.ls = uint16_t((c.ls & 0xFF00) | v); break;
        case 5: c.ls = uint16_t((c.ls & 0x00FF) | v << 8); break;
        case 6:
            c.st = uint32_t(v) << 19;
            if (!(on_ & (1 << index_))) c.addr = c.st;  // a stopped channel starts from ST
            break;
        case 7:
            if (v & 0x40) index_ = v & 7;
            else bank_ = v & 0x0F;
            enabled_ = v & 0x80;
            break;
        case 8:
            // 0 = channel on. A channel that is off is held at its start address.
            on_ = uint8_t(~v);
            for (int i = 0; i < 8; ++i)
                if (v & (1 << i)) chan_[i].addr = chan_[i].st;
            break;
        default: break;
    }
}

std::string Pcm::describe(int ch) const {
    const Channel& c = chan_[ch & 7];
    char b[96];
    std::snprintf(b, sizeof b, "ch%d env %02X pan %02X fd %04X st %04X ls %04X at %04X (byte %02X)", ch & 7,
                  unsigned(c.env), unsigned(c.pan), unsigned(c.fd), unsigned(c.st >> 11), unsigned(c.ls),
                  unsigned((c.addr >> 11) & 0xFFFF), unsigned(ram_[(c.addr >> 11) & 0xFFFF]));
    return b;
}

void Pcm::run(uint64_t samples, std::vector<int16_t>* out) {
    if (!enabled_) {
        if (out) out->insert(out->end(), size_t(samples) * 2, int16_t(0));
        return;
    }
    for (uint64_t n = 0; n < samples; ++n) {
        int l = 0, r = 0;
        for (int i = 0; i < 8; ++i) {
            if (!(on_ & (1 << i))) continue;
            Channel& c = chan_[i];
            uint8_t d = ram_[(c.addr >> 11) & 0xFFFF];
            if (d == 0xFF) {  // loop marker: jump to the loop address
                c.addr = uint32_t(c.ls) << 11;
                d = ram_[c.ls];
            } else {
                c.addr = (c.addr + c.fd) & 0x7FFFFFF;
            }
            if (d == 0xFF) continue;  // a loop onto a loop marker is silent
            // Sign-magnitude: bit 7 set = positive.
            int s = (d & 0x80) ? (d & 0x7F) : -(d & 0x7F);
            l += (s * c.env * (c.pan & 0x0F)) >> 5;
            r += (s * c.env * (c.pan >> 4)) >> 5;
        }
        if (out) {
            out->push_back(int16_t(std::clamp(l, -32768, 32767)));
            out->push_back(int16_t(std::clamp(r, -32768, 32767)));
        }
    }
}

}  // namespace snr
