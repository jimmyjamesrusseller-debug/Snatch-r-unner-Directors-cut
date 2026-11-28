#include "snr/iso9660.h"

#include "snr/bytes.h"

#include <cstring>
#include <set>

namespace snr {
namespace {

struct Ctx {
    const SectorReader& read;
    IsoVolume& vol;
    std::string& err;
    std::set<uint32_t> visited;  // guards against directory loops in damaged images
};

bool readDir(Ctx& c, uint32_t lba, uint32_t size, const std::string& prefix, int depth) {
    if (depth > 8) { c.err = "directory tree too deep"; return false; }
    if (!c.visited.insert(lba).second) return true;
    uint8_t sec[2048];
    uint32_t sectors = (size + 2047) / 2048;
    for (uint32_t s = 0; s < sectors; ++s) {
        if (!c.read(lba + s, sec)) { c.err = "read error in directory at LBA " + std::to_string(lba + s); return false; }
        uint32_t pos = 0;
        while (pos < 2048) {
            uint8_t len = sec[pos];
            if (len == 0) break;  // rest of sector is padding
            if (len < 34 || pos + len > 2048) { c.err = "bad directory record"; return false; }
            const uint8_t* r = sec + pos;
            uint8_t nameLen = r[32];
            if (33u + nameLen > len) { c.err = "bad name length"; return false; }
            IsoEntry e;
            e.lba = le32(r + 2);
            e.size = le32(r + 10);
            e.isDir = (r[25] & 0x02) != 0;
            bool self = nameLen == 1 && (r[33] == 0 || r[33] == 1);
            if (!self) {
                std::string name(reinterpret_cast<const char*>(r + 33), nameLen);
                auto semi = name.find(';');
                if (semi != std::string::npos) name.resize(semi);
                if (!name.empty() && name.back() == '.') name.pop_back();
                e.path = prefix + name;
                c.vol.entries.push_back(e);
                if (e.isDir && !readDir(c, e.lba, e.size, e.path + "/", depth + 1)) return false;
            }
            pos += len;
        }
    }
    return true;
}

}  // namespace

const IsoEntry* IsoVolume::find(const std::string& path) const {
    for (auto& e : entries) if (e.path == path) return &e;
    return nullptr;
}

bool readIsoVolume(const SectorReader& read, IsoVolume& out, std::string& err) {
    uint8_t pvd[2048];
    bool found = false;
    for (uint32_t lba = 16; lba < 32; ++lba) {
        if (!read(lba, pvd)) { err = "cannot read volume descriptor"; return false; }
        if (std::memcmp(pvd + 1, "CD001", 5) != 0) { err = "no ISO9660 volume descriptor"; return false; }
        if (pvd[0] == 1) { found = true; break; }
        if (pvd[0] == 255) break;
    }
    if (!found) { err = "no primary volume descriptor"; return false; }
    out = IsoVolume{};
    out.volumeId = field(pvd + 40, 32);
    const uint8_t* root = pvd + 156;
    Ctx c{read, out, err, {}};
    return readDir(c, le32(root + 2), le32(root + 10), "", 0);
}

}  // namespace snr
