// The Mega Drive's YM2612 FM chip, which Snatcher's main CPU writes directly at $A04000-$A04003.
// The chip itself is ymfm (BSD-3-Clause); this wrapper clocks it from the main CPU's cycle count
// and runs its two timers, which sound drivers poll through the status register.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace snr {

class Fm {
public:
    static constexpr uint64_t kCyclesPerSample = 144;  // main CPU cycles (7.67 MHz / 144 = 53.3 kHz)

    Fm();
    ~Fm();
    void reset();

    // Port access at main CPU time `now` (in main cycles). port = address & 3.
    uint8_t read(uint32_t port, uint64_t now);
    void write(uint32_t port, uint8_t v, uint64_t now);

    // Runs the chip up to `now`, appending interleaved stereo samples to out.
    void run(uint64_t now, std::vector<int16_t>& out);

    uint64_t writes() const { return writes_; }

    // Save state (the chip's own registers and envelopes through ymfm's save/restore).
    void saveState(std::vector<uint8_t>& out);
    bool loadState(const std::vector<uint8_t>& in);

private:
    struct Chip;
    std::unique_ptr<Chip> chip_;
    std::vector<int16_t> pending_;  // samples made while syncing for a port access
    uint64_t writes_ = 0;
};

}  // namespace snr
