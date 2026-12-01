// Ricoh RF5C164: the Sega CD's 8-channel PCM chip, as the sub CPU sees it at $FF0000-$FF3FFF.
// It plays 8-bit sign-magnitude samples from its own 64 KB wave RAM, one sample per channel every
// 384 sub CPU cycles (about 32.6 kHz). Games read the channels' play positions back, so the
// chip has to run in step with the sub CPU even when no sound is heard.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace snr {

class Pcm {
public:
    static constexpr uint64_t kCyclesPerSample = 384;  // sub CPU cycles

    void reset();

    // Register and wave RAM access. reg is the chip address: (cpu address >> 1) & 0x1FFF.
    // $0000-$0008: channel registers (write), $0010-$001F: play positions (read),
    // $1000-$1FFF: the selected 4 KB bank of wave RAM.
    uint8_t read(uint32_t reg) const;
    void write(uint32_t reg, uint8_t v);

    // Runs the chip for this many samples. If out is given, appends interleaved L/R samples.
    void run(uint64_t samples, std::vector<int16_t>* out);

    // Wave RAM in the bank the CPU has selected (for CDC DMA to PCM RAM).
    uint8_t* bankRam() { return &ram_[size_t(bank_) << 12]; }

    // State, for reports and tests.
    bool enabled() const { return enabled_; }
    uint8_t channelsOn() const { return on_; }
    uint32_t position(int ch) const { return chan_[ch & 7].addr >> 11; }
    // One channel's registers and the wave byte at its position, for reports.
    std::string describe(int ch) const;

    template <class S>
    void state(S& s) {
        s.vec(ram_);
        s.bytes(chan_, sizeof chan_);
        s.pod(bank_); s.pod(index_); s.pod(on_); s.pod(enabled_);
    }

private:
    struct Channel {
        uint8_t env = 0, pan = 0xFF;
        uint16_t fd = 0, ls = 0;
        uint32_t st = 0;    // start address, 16.11 fixed point
        uint32_t addr = 0;  // play position, 16.11 fixed point
    };
    std::vector<uint8_t> ram_ = std::vector<uint8_t>(0x10000);
    Channel chan_[8];
    uint8_t bank_ = 0, index_ = 0, on_ = 0;
    bool enabled_ = false;
};

}  // namespace snr
