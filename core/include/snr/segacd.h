// The Sega CD machine: main and sub 68000s, their memory maps, the gate array, the VDP's
// registers and timing, and a stand-in (HLE) BIOS, so the game's own boot code can run without
// a BIOS file. Not here yet: drawing the picture, sound, and controller input.
#pragma once

#include "snr/disc.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace snr {

struct CpuReport {
    std::string name;
    uint32_t startPc = 0;
    uint32_t pc = 0;
    uint64_t instructions = 0;
    bool stopped = false;
    std::string state;                  // running / waiting for V-blank / why it stopped
    std::vector<std::string> trace;     // last instructions, disassembled
    std::vector<std::string> unmapped;  // first unemulated addresses touched (with the PC)
};

struct RunReport {
    uint32_t ipLoadSize = 0;
    uint32_t spLoadSize = 0;
    uint32_t spEntries[4] = {};         // SP init, main, int2, user
    uint32_t frames = 0;
    CpuReport main, sub;
    std::map<int, uint64_t> cdbiosCalls;  // _CDBIOS function -> count
    std::map<int, uint64_t> buramCalls;   // _BURAM function -> count
    uint32_t cdReads = 0;
    uint32_t sectorsRead = 0;
    std::vector<std::string> events;      // notable things in order, with the frame number
    uint64_t vdpWrites = 0;
    uint64_t vdpDmas = 0;
    bool displayOn = false;
    std::string cdAudio;                  // what the CD audio is doing at the end
};

class SegaCd {
public:
    SegaCd();
    ~SegaCd();

    // Copies the IP to main RAM ($FF0000) and the SP to sub PRG-RAM ($6000), builds the
    // stand-in BIOS and resets the machine. The disc must outlive this object.
    bool loadBootPrograms(const Disc& disc, std::string& err);

    // Runs the machine for up to this many video frames (60 per second).
    RunReport run(uint32_t frames);

    // Direct memory access for tests and tools (no side effects).
    uint8_t mainRead8(uint32_t addr);
    uint8_t subRead8(uint32_t addr);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// Text summary of a run, for the app's report screen.
std::string describeRun(const RunReport& r);

}  // namespace snr
