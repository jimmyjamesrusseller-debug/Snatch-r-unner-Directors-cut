// Internal: CD images in MAME's CHD format, read through libchdr.
#pragma once

#include "snr/disc.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace snr {

class ChdImage {
public:
    ~ChdImage();
    // path may be "fd:N" (see file_io.h). On success fills tracks, with Track::fileOffset
    // holding the physical frame index of each track's INDEX 01.
    static std::unique_ptr<ChdImage> open(const std::string& path, std::vector<Track>& tracks, std::string& err);
    // Copies the 2352-byte sector at a physical frame index. Audio stays in CHD byte order (big-endian).
    bool readFrame(uint64_t frame, uint8_t* out2352);

private:
    ChdImage() = default;
    void* chd_ = nullptr;   // chd_file*
    void* file_ = nullptr;  // FILE*
    uint32_t hunkBytes_ = 0;
    uint32_t framesPerHunk_ = 0;
    uint64_t totalHunks_ = 0;
    int64_t cachedHunk_ = -1;
    std::vector<uint8_t> hunk_;
};

}  // namespace snr
