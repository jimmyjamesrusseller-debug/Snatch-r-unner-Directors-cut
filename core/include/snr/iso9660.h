// Minimal ISO9660 reader for the data track of a Sega CD disc.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace snr {

struct IsoEntry {
    std::string path;   // e.g. "SP01.BIN" or "DIR/FILE.BIN", version suffix stripped
    uint32_t lba = 0;   // extent start, relative to the data track
    uint32_t size = 0;  // bytes
    bool isDir = false;
};

// Reads 2048-byte sectors; returns false on error.
using SectorReader = std::function<bool(uint32_t lba, uint8_t* out2048)>;

struct IsoVolume {
    std::string volumeId;
    std::vector<IsoEntry> entries;  // files and directories, depth-first, in directory order
    const IsoEntry* find(const std::string& path) const;
};

bool readIsoVolume(const SectorReader& read, IsoVolume& out, std::string& err);

}  // namespace snr
