// The Sega CD machine: main and sub 68000s with their memory maps.
// Phase 2 step 1: memory, boot from the disc, and a boot probe. No BIOS, video or sound yet:
// a CPU that jumps into BIOS code or touches unemulated hardware is stopped and reported.
#pragma once

#include "snr/disc.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snr {

struct CpuProbe {
    std::string name;
    uint32_t startPc = 0;
    uint32_t pc = 0;
    uint64_t instructions = 0;
    bool stopped = false;
    std::string stopReason;            // why it stopped, if it did
    std::vector<std::string> unmapped; // first unemulated addresses it touched
};

struct BootProbe {
    uint32_t ipLoadSize = 0;
    uint32_t spLoadSize = 0;
    uint16_t spEntryOffsets[4] = {};   // the SP's entry table at $6020
    uint32_t spEntries[4] = {};        // the entry addresses they point to
    CpuProbe main, sub;
};

class SegaCd {
public:
    SegaCd();
    ~SegaCd();

    // Copies the IP to main RAM ($FF0000) and the SP to sub PRG-RAM ($6000).
    bool loadBootPrograms(const Disc& disc, std::string& err);

    // Runs both CPUs, alternating, for up to maxInstructions each, stopping each one at the
    // first BIOS call or unemulated access.
    BootProbe probeBoot(uint64_t maxInstructions);

    // Direct memory access for tests and tools.
    uint8_t mainRead8(uint32_t addr);
    uint8_t subRead8(uint32_t addr);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
    BootProbe loaded_;
};

// Text summary of a boot probe.
std::string describeBootProbe(const BootProbe& p);

}  // namespace snr
