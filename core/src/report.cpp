#include "snr/report.h"

#include "snr/iso9660.h"
#include "snr/segacd_header.h"

#include <cstdarg>
#include <cstdio>

namespace snr {
namespace {

void appendf(std::string& s, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    s += buf;
}

const char* modeName(TrackMode m) {
    switch (m) {
        case TrackMode::Mode1_2048: return "MODE1/2048";
        case TrackMode::Mode1_2352: return "MODE1/2352";
        default: return "AUDIO";
    }
}

}  // namespace

bool describeDisc(const Disc& disc, std::string& out, std::string& err) {
    appendf(out, "Tracks: %zu\n", disc.tracks().size());
    for (auto& t : disc.tracks())
        appendf(out, "  %02d  %-10s  LBA %7u  %7u sectors\n", t.number, modeName(t.mode), t.startLba, t.sectorCount);

    uint8_t hdr[512];
    SegaCdHeader h;
    if (!disc.readData(0, hdr, sizeof hdr)) { err = "cannot read the data track"; return false; }
    if (!parseSegaCdHeader(hdr, h, err)) return false;
    appendf(out, "\nSystem area\n  volume  %s\n  system  %s\n  serial  %s\n  region  %s\n",
            h.volumeName.c_str(), h.systemName.c_str(), h.serial.c_str(), h.region.c_str());
    appendf(out, "  IP      offset 0x%X  size 0x%X\n  SP      offset 0x%X  size 0x%X\n",
            h.ipOffset, h.ipSize, h.spOffset, h.spSize);
    appendf(out, "  target disc: %s\n", isTargetDisc(h) ? "yes (US release)" : "NO - unsupported disc");

    IsoVolume vol;
    SectorReader rd = [&](uint32_t lba, uint8_t* o) { return disc.readDataSector(lba, o); };
    if (!readIsoVolume(rd, vol, err)) return false;
    appendf(out, "\nFiles (volume %s): %zu\n", vol.volumeId.c_str(), vol.entries.size());
    for (auto& e : vol.entries)
        appendf(out, "  %-20s %s LBA %6u  %10u bytes\n", e.path.c_str(), e.isDir ? "<dir>" : "     ", e.lba, e.size);
    return true;
}

}  // namespace snr
