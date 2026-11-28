#include "snr/segacd_header.h"

#include "snr/bytes.h"

#include <cstring>

namespace snr {

bool parseSegaCdHeader(const uint8_t* d, SegaCdHeader& h, std::string& err) {
    if (std::memcmp(d, "SEGADISCSYSTEM", 14) != 0) { err = "not a Sega CD data track"; return false; }
    h.discId = field(d, 16);
    h.volumeName = field(d + 0x10, 11);
    h.systemName = field(d + 0x20, 11);
    h.ipOffset = be32(d + 0x30);
    h.ipSize = be32(d + 0x34);
    h.spOffset = be32(d + 0x40);
    h.spSize = be32(d + 0x44);
    h.hardware = field(d + 0x100, 16);
    h.serial = field(d + 0x180, 14);
    h.region = field(d + 0x1F0, 3);
    return true;
}

bool isTargetDisc(const SegaCdHeader& h) {
    return h.serial.find("T-95035") != std::string::npos;
}

}  // namespace snr
