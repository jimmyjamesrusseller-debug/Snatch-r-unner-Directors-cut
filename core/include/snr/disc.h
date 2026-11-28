// Disc image access: CUE/BIN parsing and raw sector reads.
// Supports single-file and one-file-per-track (redump style) cue sheets.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace snr {

enum class TrackMode { Mode1_2048, Mode1_2352, Audio };

struct Track {
    int number = 0;
    TrackMode mode = TrackMode::Audio;
    std::string file;          // path of the backing file (or "fd:N")
    uint64_t fileOffset = 0;   // CUE: byte offset of INDEX 01 in the file; CHD: its frame index
    uint32_t startLba = 0;     // absolute disc LBA of INDEX 01
    uint32_t sectorCount = 0;  // sectors from INDEX 01 to the end of the track
    uint32_t sectorSize() const { return mode == TrackMode::Mode1_2048 ? 2048 : 2352; }
};

class ChdImage;

class Disc {
public:
    ~Disc();

    // Opens a .cue sheet or a .chd image, chosen by file extension.
    static std::unique_ptr<Disc> open(const std::string& path, std::string& err);

    // Opens a CHD CD image. path may be "fd:N".
    static std::unique_ptr<Disc> openChd(const std::string& path, std::string& err);

    // Opens a .cue sheet. Returns nullptr and fills err on failure.
    static std::unique_ptr<Disc> openCue(const std::string& cuePath, std::string& err);

    // Builds a disc from cue sheet text. resolve maps each FILE name in the sheet to a
    // readable path (on Android, a /proc/self/fd/N path from the Storage Access Framework);
    // an empty result means the file is missing.
    static std::unique_ptr<Disc> fromCueText(const std::string& cueText,
                                             const std::function<std::string(const std::string&)>& resolve,
                                             std::string& err);

    const std::vector<Track>& tracks() const { return tracks_; }

    // Reads one 2048-byte user-data sector from the first data track.
    // lba is relative to the start of that track.
    bool readDataSector(uint32_t lba, uint8_t* out2048) const;

    // Reads `size` bytes starting at byte `offset` of the first data track's user data.
    bool readData(uint64_t offset, uint8_t* out, size_t size) const;

    // Reads raw 2352-byte audio frames from an audio track.
    bool readAudio(int trackNumber, uint32_t lba, uint8_t* out, uint32_t sectors) const;

    const Track* dataTrack() const;

private:
    Disc();
    bool readFrame(const Track& t, uint32_t lba, uint8_t* out2352) const;

    std::vector<Track> tracks_;
    std::unique_ptr<ChdImage> chd_;  // set for CHD images
};

using PathResolver = std::function<std::string(const std::string& fileName)>;
using FileSizer = std::function<uint64_t(const std::string& path)>;

// Parses cue sheet text. resolve turns each FILE name into a path; fileSize gives each
// backing file's length (needed for the last track in each file).
bool parseCue(const std::string& text, const PathResolver& resolve, const FileSizer& fileSize,
              std::vector<Track>& out, std::string& err);

// Resolver for cue sheets on a normal file system: relative names are joined to baseDir.
PathResolver dirResolver(const std::string& baseDir);

}  // namespace snr
