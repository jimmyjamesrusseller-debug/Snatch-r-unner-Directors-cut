// Sega CD system area (first sectors of the data track).
#pragma once

#include <cstdint>
#include <string>

namespace snr {

struct SegaCdHeader {
    std::string discId;      // "SEGADISCSYSTEM"
    std::string volumeName;
    std::string systemName;
    uint32_t ipOffset = 0;   // main-CPU initial program, byte offset in the data track
    uint32_t ipSize = 0;
    uint32_t spOffset = 0;   // sub-CPU system program
    uint32_t spSize = 0;
    std::string hardware;    // "SEGA MEGA DRIVE" / "SEGA GENESIS"
    std::string serial;      // product code field
    std::string region;
};

// Parses the 512-byte header at the start of the data track.
bool parseSegaCdHeader(const uint8_t* data512, SegaCdHeader& out, std::string& err);

// True for the disc this engine targets: the US release, product code T-95035.
bool isTargetDisc(const SegaCdHeader& h);

}  // namespace snr
