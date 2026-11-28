#include "snr/disc.h"

#include "snr/file_io.h"
#include "chd_image.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace snr {
namespace {

std::string dirOf(const std::string& path) {
    auto pos = path.find_last_of("/\\");
    return pos == std::string::npos ? std::string() : path.substr(0, pos + 1);
}


std::string upper(std::string s) {
    for (auto& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

bool parseMsf(const std::string& s, uint32_t& frames) {
    unsigned m, sec, f;
    if (std::sscanf(s.c_str(), "%u:%u:%u", &m, &sec, &f) != 3 || sec >= 60 || f >= 75) return false;
    frames = (m * 60 + sec) * 75 + f;
    return true;
}

// Reads the rest of a FILE line: a quoted name or a bare word.
std::string readFileName(std::istringstream& line) {
    std::string rest;
    std::getline(line, rest);
    size_t a = rest.find('"');
    if (a != std::string::npos) {
        size_t b = rest.find('"', a + 1);
        return b == std::string::npos ? std::string() : rest.substr(a + 1, b - a - 1);
    }
    std::istringstream w(rest);
    std::string name;
    w >> name;
    return name;
}

}  // namespace

PathResolver dirResolver(const std::string& baseDir) {
    return [baseDir](const std::string& name) {
        bool absolute = !name.empty() && (name[0] == '/' || (name.size() > 1 && name[1] == ':'));
        return absolute ? name : baseDir + name;
    };
}

bool parseCue(const std::string& text, const PathResolver& resolve, const FileSizer& fileSize,
              std::vector<Track>& out, std::string& err) {
    struct Pending { Track t; uint32_t index1 = UINT32_MAX; int fileIdx = -1; };
    std::vector<std::string> files;
    std::vector<Pending> pend;
    std::istringstream in(text);
    std::string raw;
    int lineNo = 0;
    while (std::getline(in, raw)) {
        ++lineNo;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        std::istringstream line(raw);
        std::string cmd;
        if (!(line >> cmd)) continue;
        cmd = upper(cmd);
        if (cmd == "FILE") {
            std::string name = readFileName(line);
            if (name.empty()) { err = "line " + std::to_string(lineNo) + ": bad FILE"; return false; }
            std::string path = resolve(name);
            if (path.empty()) { err = "missing file: " + name; return false; }
            files.push_back(path);
        } else if (cmd == "TRACK") {
            if (files.empty()) { err = "TRACK before FILE"; return false; }
            Pending p;
            std::string mode;
            line >> p.t.number >> mode;
            mode = upper(mode);
            if (mode == "MODE1/2048") p.t.mode = TrackMode::Mode1_2048;
            else if (mode == "MODE1/2352") p.t.mode = TrackMode::Mode1_2352;
            else if (mode == "AUDIO") p.t.mode = TrackMode::Audio;
            else { err = "unsupported track mode " + mode; return false; }
            p.fileIdx = int(files.size()) - 1;
            p.t.file = files.back();
            pend.push_back(p);
        } else if (cmd == "INDEX") {
            if (pend.empty()) { err = "INDEX before TRACK"; return false; }
            int idx; std::string msf; uint32_t frames;
            line >> idx >> msf;
            if (!parseMsf(msf, frames)) { err = "line " + std::to_string(lineNo) + ": bad time"; return false; }
            if (idx == 1) pend.back().index1 = frames;
        }
        // REM, PREGAP, POSTGAP, CATALOG, FLAGS... are not needed to locate data.
    }
    if (pend.empty()) { err = "no tracks in cue sheet"; return false; }

    out.clear();
    uint32_t discLba = 0;
    for (size_t i = 0; i < pend.size(); ++i) {
        Pending& p = pend[i];
        if (p.index1 == UINT32_MAX) { err = "track " + std::to_string(p.t.number) + " has no INDEX 01"; return false; }
        uint32_t ss = p.t.sectorSize();
        p.t.fileOffset = uint64_t(p.index1) * ss;
        bool lastInFile = i + 1 == pend.size() || pend[i + 1].fileIdx != p.fileIdx;
        uint64_t endByte;
        if (lastInFile) {
            endByte = fileSize(p.t.file);
            if (endByte == 0) { err = "cannot read " + p.t.file; return false; }
        } else {
            // Next track's INDEX 00 is not tracked; its INDEX 01 is the conservative end.
            endByte = uint64_t(pend[i + 1].index1) * ss;
        }
        if (endByte < p.t.fileOffset) { err = "track " + std::to_string(p.t.number) + " past end of file"; return false; }
        p.t.sectorCount = uint32_t((endByte - p.t.fileOffset) / ss);
        // Absolute LBA: sectors of all earlier files plus the offset within this file.
        p.t.startLba = discLba + p.index1;
        if (lastInFile) discLba += uint32_t(endByte / ss);
        out.push_back(p.t);
    }
    return true;
}

Disc::Disc() = default;
Disc::~Disc() = default;

std::unique_ptr<Disc> Disc::open(const std::string& path, std::string& err) {
    std::string ext = path.size() >= 4 ? upper(path.substr(path.size() - 4)) : std::string();
    if (ext == ".CHD") return openChd(path, err);
    if (ext == ".CUE") return openCue(path, err);
    err = "unsupported disc image (use .cue or .chd): " + path;
    return nullptr;
}

std::unique_ptr<Disc> Disc::openChd(const std::string& path, std::string& err) {
    auto disc = std::unique_ptr<Disc>(new Disc());
    disc->chd_ = ChdImage::open(path, disc->tracks_, err);
    if (!disc->chd_) return nullptr;
    if (!disc->dataTrack()) { err = "no data track"; return nullptr; }
    return disc;
}

bool Disc::readFrame(const Track& t, uint32_t lba, uint8_t* out) const {
    return chd_->readFrame(t.fileOffset + lba, out);
}

std::unique_ptr<Disc> Disc::openCue(const std::string& cuePath, std::string& err) {
    std::ifstream f(cuePath, std::ios::binary);
    if (!f) { err = "cannot open " + cuePath; return nullptr; }
    std::stringstream ss;
    ss << f.rdbuf();
    return fromCueText(ss.str(), dirResolver(dirOf(cuePath)), err);
}

std::unique_ptr<Disc> Disc::fromCueText(const std::string& cueText, const PathResolver& resolve,
                                        std::string& err) {
    auto disc = std::unique_ptr<Disc>(new Disc());
    if (!parseCue(cueText, resolve, fileSize, disc->tracks_, err)) return nullptr;
    if (!disc->dataTrack()) { err = "no data track"; return nullptr; }
    return disc;
}

const Track* Disc::dataTrack() const {
    for (auto& t : tracks_) if (t.mode != TrackMode::Audio) return &t;
    return nullptr;
}

bool Disc::readDataSector(uint32_t lba, uint8_t* out) const {
    const Track* t = dataTrack();
    if (!t || lba >= t->sectorCount) return false;
    if (chd_) {
        uint8_t frame[2352];
        if (!readFrame(*t, lba, frame)) return false;
        const uint8_t* user = frame + (t->mode == TrackMode::Mode1_2352 ? 16 : 0);  // skip sync + header
        std::copy(user, user + 2048, out);
        return true;
    }
    uint64_t pos = t->fileOffset + uint64_t(lba) * t->sectorSize();
    if (t->mode == TrackMode::Mode1_2352) pos += 16;  // 12 sync + 4 header bytes
    return readAt(t->file, pos, out, 2048);
}

bool Disc::readData(uint64_t offset, uint8_t* out, size_t size) const {
    uint8_t sector[2048];
    while (size) {
        uint32_t lba = uint32_t(offset / 2048);
        size_t within = size_t(offset % 2048);
        size_t n = std::min(size, size_t(2048) - within);
        if (!readDataSector(lba, sector)) return false;
        std::copy(sector + within, sector + within + n, out);
        out += n; offset += n; size -= n;
    }
    return true;
}

bool Disc::readAudio(int trackNumber, uint32_t lba, uint8_t* out, uint32_t sectors) const {
    for (auto& t : tracks_) {
        if (t.number != trackNumber || t.mode != TrackMode::Audio) continue;
        if (lba + sectors > t.sectorCount) return false;
        if (chd_) {
            // CHD stores CD audio big-endian; return little-endian like a BIN file.
            for (uint32_t i = 0; i < sectors; ++i) {
                uint8_t* f = out + size_t(i) * 2352;
                if (!readFrame(t, lba + i, f)) return false;
                for (size_t b = 0; b < 2352; b += 2) std::swap(f[b], f[b + 1]);
            }
            return true;
        }
        return readAt(t.file, t.fileOffset + uint64_t(lba) * 2352, out, size_t(sectors) * 2352);
    }
    return false;
}

}  // namespace snr
