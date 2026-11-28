// snr-disc: inspect a user's own Sega CD disc image without extracting anything.
//   snr-disc <game.cue>
#include "snr/disc.h"
#include "snr/iso9660.h"
#include "snr/segacd_header.h"

#include <cstdio>

using namespace snr;

static const char* modeName(TrackMode m) {
    switch (m) {
        case TrackMode::Mode1_2048: return "MODE1/2048";
        case TrackMode::Mode1_2352: return "MODE1/2352";
        default: return "AUDIO";
    }
}

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: %s <disc.cue>\n", argv[0]); return 2; }
    std::string err;
    auto disc = Disc::openCue(argv[1], err);
    if (!disc) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }

    std::printf("Tracks: %zu\n", disc->tracks().size());
    for (auto& t : disc->tracks())
        std::printf("  %02d  %-10s  LBA %7u  %7u sectors\n", t.number, modeName(t.mode), t.startLba, t.sectorCount);

    uint8_t hdr[512];
    SegaCdHeader h;
    if (!disc->readData(0, hdr, sizeof hdr) || !parseSegaCdHeader(hdr, h, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }
    std::printf("\nSystem area\n  volume  %s\n  system  %s\n  serial  %s\n  region  %s\n",
                h.volumeName.c_str(), h.systemName.c_str(), h.serial.c_str(), h.region.c_str());
    std::printf("  IP      offset 0x%X  size 0x%X\n  SP      offset 0x%X  size 0x%X\n",
                h.ipOffset, h.ipSize, h.spOffset, h.spSize);
    std::printf("  target disc: %s\n", isTargetDisc(h) ? "yes (US release)" : "NO - unsupported disc");

    IsoVolume vol;
    SectorReader rd = [&](uint32_t lba, uint8_t* out) { return disc->readDataSector(lba, out); };
    if (!readIsoVolume(rd, vol, err)) { std::fprintf(stderr, "error: %s\n", err.c_str()); return 1; }
    std::printf("\nFiles (volume %s): %zu\n", vol.volumeId.c_str(), vol.entries.size());
    for (auto& e : vol.entries)
        std::printf("  %-20s %s LBA %6u  %10u bytes\n", e.path.c_str(), e.isDir ? "<dir>" : "     ", e.lba, e.size);
    return 0;
}
