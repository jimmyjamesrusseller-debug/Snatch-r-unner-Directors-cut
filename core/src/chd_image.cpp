#include "chd_image.h"

#include <libchdr/cdrom.h>
#include <libchdr/chd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace snr {
namespace {

FILE* openFile(const std::string& path) {
#if !defined(_WIN32)
    if (path.compare(0, 3, "fd:") == 0) {
        char* end = nullptr;
        long fd = std::strtol(path.c_str() + 3, &end, 10);
        if (path.size() == 3 || *end != '\0' || fd < 0) return nullptr;
        int copy = dup(int(fd));  // fclose must not close the caller's descriptor
        if (copy < 0) return nullptr;
        FILE* f = fdopen(copy, "rb");
        if (!f) close(copy);
        return f;
    }
#endif
    return std::fopen(path.c_str(), "rb");
}

bool modeFromType(const char* type, TrackMode& mode) {
    if (std::strcmp(type, "MODE1_RAW") == 0) { mode = TrackMode::Mode1_2352; return true; }
    if (std::strcmp(type, "MODE1") == 0) { mode = TrackMode::Mode1_2048; return true; }
    if (std::strcmp(type, "AUDIO") == 0) { mode = TrackMode::Audio; return true; }
    return false;
}

}  // namespace

ChdImage::~ChdImage() {
    if (chd_) chd_close(static_cast<chd_file*>(chd_));
    if (file_) std::fclose(static_cast<FILE*>(file_));
}

std::unique_ptr<ChdImage> ChdImage::open(const std::string& path, std::vector<Track>& tracks, std::string& err) {
    std::unique_ptr<ChdImage> img(new ChdImage());
    FILE* f = openFile(path);
    if (!f) { err = "cannot open " + path; return nullptr; }
    img->file_ = f;
    chd_file* chd = nullptr;
    chd_error e = chd_open_file(f, CHD_OPEN_READ, nullptr, &chd);
    if (e != CHDERR_NONE) { err = std::string("not a readable CHD: ") + chd_error_string(e); return nullptr; }
    img->chd_ = chd;
    const chd_header* h = chd_get_header(chd);
    img->hunkBytes_ = h->hunkbytes;
    img->framesPerHunk_ = h->hunkbytes / CD_FRAME_SIZE;
    img->totalHunks_ = h->totalhunks;
    if (img->framesPerHunk_ == 0 || h->hunkbytes % CD_FRAME_SIZE != 0) { err = "CHD is not a CD image"; return nullptr; }
    img->hunk_.resize(h->hunkbytes);

    tracks.clear();
    uint64_t physical = 0;  // frame index in the CHD
    uint32_t logical = 0;   // disc LBA
    for (uint32_t i = 0;; ++i) {
        char meta[256] = {};
        uint32_t len = 0;
        int number = 0, frames = 0, pregap = 0, postgap = 0;
        char type[64] = {}, sub[64] = {}, pgtype[64] = {}, pgsub[64] = {};
        if (chd_get_metadata(chd, CDROM_TRACK_METADATA2_TAG, i, meta, sizeof meta - 1, &len, nullptr, nullptr) == CHDERR_NONE) {
            if (std::sscanf(meta, CDROM_TRACK_METADATA2_FORMAT, &number, type, sub, &frames, &pregap, pgtype, pgsub, &postgap) != 8) {
                err = "bad CHD track metadata"; return nullptr;
            }
        } else if (chd_get_metadata(chd, CDROM_TRACK_METADATA_TAG, i, meta, sizeof meta - 1, &len, nullptr, nullptr) == CHDERR_NONE) {
            if (std::sscanf(meta, CDROM_TRACK_METADATA_FORMAT, &number, type, sub, &frames) != 4) {
                err = "bad CHD track metadata"; return nullptr;
            }
        } else {
            break;
        }
        Track t;
        t.number = number;
        if (!modeFromType(type, t.mode)) { err = std::string("unsupported CHD track type ") + type; return nullptr; }
        bool pregapStored = pgtype[0] == 'V';
        if (frames <= 0 || pregap < 0 || (pregapStored && pregap >= frames)) { err = "bad CHD track length"; return nullptr; }
        t.file = path;
        if (pregapStored) {
            t.startLba = logical + uint32_t(pregap);
            t.fileOffset = physical + uint64_t(pregap);
            t.sectorCount = uint32_t(frames - pregap);
        } else {
            t.startLba = logical + uint32_t(pregap);
            t.fileOffset = physical;
            t.sectorCount = uint32_t(frames);
        }
        logical = t.startLba + t.sectorCount;
        physical += (uint64_t(frames) + CD_TRACK_PADDING - 1) / CD_TRACK_PADDING * CD_TRACK_PADDING;
        tracks.push_back(t);
    }
    if (tracks.empty()) { err = "CHD has no CD track metadata"; return nullptr; }
    if ((physical + img->framesPerHunk_ - 1) / img->framesPerHunk_ > img->totalHunks_) { err = "CHD is truncated"; return nullptr; }
    return img;
}

bool ChdImage::readFrame(uint64_t frame, uint8_t* out) {
    uint64_t hunk = frame / framesPerHunk_;
    if (hunk >= totalHunks_) return false;
    if (int64_t(hunk) != cachedHunk_) {
        if (chd_read(static_cast<chd_file*>(chd_), uint32_t(hunk), hunk_.data()) != CHDERR_NONE) { cachedHunk_ = -1; return false; }
        cachedHunk_ = int64_t(hunk);
    }
    std::memcpy(out, hunk_.data() + (frame % framesPerHunk_) * CD_FRAME_SIZE, 2352);
    return true;
}

}  // namespace snr
