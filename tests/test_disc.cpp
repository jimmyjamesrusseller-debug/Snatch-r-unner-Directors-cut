// Builds small synthetic disc images (made-up content, no game data) and reads them back.
#include "test.h"

#include "snr/disc.h"
#include "snr/iso9660.h"
#include "snr/report.h"
#include "snr/segacd_header.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>

using namespace snr;
namespace fs = std::filesystem;

namespace {

using Sector = std::vector<uint8_t>;

void putLe32Be32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i));
    for (int i = 0; i < 4; ++i) p[4 + i] = uint8_t(v >> (24 - 8 * i));
}

// Appends one directory record; returns its length.
size_t dirRecord(uint8_t* p, const std::string& name, uint32_t lba, uint32_t size, bool dir) {
    size_t n = name.size();
    size_t len = 33 + n + ((33 + n) % 2);
    std::memset(p, 0, len);
    p[0] = uint8_t(len);
    putLe32Be32(p + 2, lba);
    putLe32Be32(p + 10, size);
    p[25] = dir ? 2 : 0;
    p[32] = uint8_t(n);
    std::memcpy(p + 33, name.data(), n);
    return len;
}

// User-data image (2048-byte sectors) of a tiny Sega CD data track:
//   LBA 0: system area, LBA 16: PVD, 17: terminator, 18: root dir, 19: SUB dir,
//   20: FILE_A.BIN (3000 bytes, spans 2 sectors), 22: B.DAT, 23: SUB/C.BIN
std::vector<Sector> buildDataTrack() {
    std::vector<Sector> s(24, Sector(2048, 0));
    uint8_t* sys = s[0].data();
    std::memcpy(sys, "SEGADISCSYSTEM  ", 16);
    std::memcpy(sys + 0x10, "TESTVOLUME ", 11);
    std::memcpy(sys + 0x20, "TESTSYSTEM ", 11);
    uint8_t ip[8] = {0, 0, 0x02, 0x00, 0, 0, 0x06, 0x00};
    std::memcpy(sys + 0x30, ip, 8);
    uint8_t sp[8] = {0, 0, 0x08, 0x00, 0, 0, 0x10, 0x00};
    std::memcpy(sys + 0x40, sp, 8);
    std::memcpy(sys + 0x100, "SEGA GENESIS    ", 16);
    std::memcpy(sys + 0x180, "GM T-95035 -00", 14);
    std::memcpy(sys + 0x1F0, "U  ", 3);

    uint8_t* pvd = s[16].data();
    pvd[0] = 1; std::memcpy(pvd + 1, "CD001", 5); pvd[6] = 1;
    std::memset(pvd + 40, ' ', 32); std::memcpy(pvd + 40, "TESTVOL", 7);
    dirRecord(pvd + 156, std::string(1, '\0'), 18, 2048, true);
    s[17][0] = 255; std::memcpy(s[17].data() + 1, "CD001", 5);

    uint8_t* root = s[18].data();
    size_t o = 0;
    o += dirRecord(root + o, std::string(1, '\0'), 18, 2048, true);
    o += dirRecord(root + o, std::string(1, '\1'), 18, 2048, true);
    o += dirRecord(root + o, "B.DAT;1", 22, 5, false);
    o += dirRecord(root + o, "FILE_A.BIN;1", 20, 3000, false);
    o += dirRecord(root + o, "SUB", 19, 2048, true);

    uint8_t* sub = s[19].data();
    o = 0;
    o += dirRecord(sub + o, std::string(1, '\0'), 19, 2048, true);
    o += dirRecord(sub + o, std::string(1, '\1'), 18, 2048, true);
    o += dirRecord(sub + o, "C.BIN;1", 23, 4, false);

    for (int i = 0; i < 3000; ++i) s[20 + i / 2048][i % 2048] = uint8_t(i * 7);
    std::memcpy(s[22].data(), "hello", 5);
    std::memcpy(s[23].data(), "\xDE\xAD\xBE\xEF", 4);
    return s;
}

void writeRaw2352(std::ofstream& f, const std::vector<Sector>& user) {
    for (size_t i = 0; i < user.size(); ++i) {
        uint8_t raw[2352] = {};
        raw[0] = 0; std::memset(raw + 1, 0xFF, 10); raw[11] = 0;  // sync
        raw[15] = 1;                                              // mode 1
        std::memcpy(raw + 16, user[i].data(), 2048);
        f.write(reinterpret_cast<char*>(raw), 2352);
    }
}

// Audio frames hold an ascending byte ramp starting at `fill`, so byte order matters.
void writeAudio(std::ofstream& f, uint32_t sectors, uint8_t fill) {
    std::vector<char> buf(2352);
    for (size_t b = 0; b < buf.size(); ++b) buf[b] = char(uint8_t(fill + b));
    for (uint32_t i = 0; i < sectors; ++i) f.write(buf.data(), 2352);
}

fs::path tempDir(const char* tag) {
    fs::path d = fs::temp_directory_path() / (std::string("snr_test_") + tag + "_" + std::to_string(std::rand()));
    fs::create_directories(d);
    return d;
}

void checkVolume(const Disc& disc) {
    uint8_t hdr[512];
    CHECK(disc.readData(0, hdr, 512));
    SegaCdHeader h;
    std::string err;
    CHECK(parseSegaCdHeader(hdr, h, err));
    CHECK_EQ(h.volumeName, std::string("TESTVOLUME"));
    CHECK_EQ(h.ipOffset, 0x200u);
    CHECK_EQ(h.ipSize, 0x600u);
    CHECK_EQ(h.spOffset, 0x800u);
    CHECK_EQ(h.spSize, 0x1000u);
    CHECK_EQ(h.hardware, std::string("SEGA GENESIS"));
    CHECK(isTargetDisc(h));

    IsoVolume vol;
    SectorReader rd = [&](uint32_t lba, uint8_t* out) { return disc.readDataSector(lba, out); };
    CHECK(readIsoVolume(rd, vol, err));
    CHECK_EQ(vol.volumeId, std::string("TESTVOL"));
    CHECK_EQ(vol.entries.size(), size_t(4));
    const IsoEntry* a = vol.find("FILE_A.BIN");
    CHECK(a != nullptr);
    if (a) {
        CHECK_EQ(a->size, 3000u);
        std::vector<uint8_t> buf(a->size);
        CHECK(disc.readData(uint64_t(a->lba) * 2048, buf.data(), buf.size()));
        bool ok = true;
        for (int i = 0; i < 3000; ++i) ok &= buf[i] == uint8_t(i * 7);
        CHECK(ok);  // crosses a sector boundary
    }
    const IsoEntry* c = vol.find("SUB/C.BIN");
    CHECK(c != nullptr);
    CHECK(vol.find("SUB") != nullptr && vol.find("SUB")->isDir);
}

}  // namespace

TEST(single_bin_cue) {
    fs::path d = tempDir("single");
    auto user = buildDataTrack();
    {
        std::ofstream f(d / "disc.bin", std::ios::binary);
        writeRaw2352(f, user);
        writeAudio(f, 150 + 10, 0x11);  // 2 s pregap + 10 sectors of track 2
    }
    std::ofstream(d / "disc.cue") <<
        "FILE \"disc.bin\" BINARY\n"
        "  TRACK 01 MODE1/2352\n"
        "    INDEX 01 00:00:00\n"
        "  TRACK 02 AUDIO\n"
        "    INDEX 00 00:00:24\n"
        "    INDEX 01 00:02:24\n";
    std::string err;
    auto disc = Disc::openCue((d / "disc.cue").string(), err);
    CHECK(disc != nullptr);
    if (!disc) { std::fprintf(stderr, "  %s\n", err.c_str()); return; }
    CHECK_EQ(disc->tracks().size(), size_t(2));
    CHECK_EQ(disc->tracks()[1].startLba, 24u + 150u);
    CHECK_EQ(disc->tracks()[1].sectorCount, 10u);
    checkVolume(*disc);
    uint8_t frame[2352];
    CHECK(disc->readAudio(2, 0, frame, 1));
    CHECK_EQ(frame[0], uint8_t(0x11));
    CHECK_EQ(frame[1], uint8_t(0x12));
    CHECK(!disc->readAudio(2, 10, frame, 1));
    fs::remove_all(d);
}

TEST(redump_multi_file_cue) {
    fs::path d = tempDir("multi");
    auto user = buildDataTrack();
    { std::ofstream f(d / "Game (Track 01).bin", std::ios::binary); writeRaw2352(f, user); }
    { std::ofstream f(d / "Game (Track 02).bin", std::ios::binary); writeAudio(f, 150 + 20, 0x22); }
    { std::ofstream f(d / "Game (Track 03).bin", std::ios::binary); writeAudio(f, 30, 0x33); }
    std::ofstream(d / "Game.cue") <<
        "FILE \"Game (Track 01).bin\" BINARY\r\n"
        "  TRACK 01 MODE1/2352\r\n"
        "    INDEX 01 00:00:00\r\n"
        "FILE \"Game (Track 02).bin\" BINARY\r\n"
        "  TRACK 02 AUDIO\r\n"
        "    INDEX 00 00:00:00\r\n"
        "    INDEX 01 00:02:00\r\n"
        "FILE \"Game (Track 03).bin\" BINARY\r\n"
        "  TRACK 03 AUDIO\r\n"
        "    INDEX 01 00:00:00\r\n";
    std::string err;
    auto disc = Disc::openCue((d / "Game.cue").string(), err);
    CHECK(disc != nullptr);
    if (!disc) { std::fprintf(stderr, "  %s\n", err.c_str()); return; }
    auto& t = disc->tracks();
    CHECK_EQ(t.size(), size_t(3));
    CHECK_EQ(t[1].startLba, 24u + 150u);
    CHECK_EQ(t[1].sectorCount, 20u);
    CHECK_EQ(t[2].startLba, 24u + 170u);
    checkVolume(*disc);
    uint8_t frame[2352];
    CHECK(disc->readAudio(3, 29, frame, 1));
    CHECK_EQ(frame[100], uint8_t(0x33 + 100));
    fs::remove_all(d);
}

TEST(iso_2048_cue) {
    fs::path d = tempDir("iso");
    auto user = buildDataTrack();
    { std::ofstream f(d / "data.iso", std::ios::binary); for (auto& s : user) f.write(reinterpret_cast<char*>(s.data()), 2048); }
    std::ofstream(d / "d.cue") << "FILE data.iso BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\n";
    std::string err;
    auto disc = Disc::openCue((d / "d.cue").string(), err);
    CHECK(disc != nullptr);
    if (disc) checkVolume(*disc);
    fs::remove_all(d);
}

TEST(cue_errors) {
    std::vector<Track> t;
    std::string err;
    FileSizer size = [](const std::string&) -> uint64_t { return 2352 * 10; };
    auto x = dirResolver("/x/");
    CHECK(!parseCue("", x, size, t, err));
    CHECK(!parseCue("TRACK 01 AUDIO\n", x, size, t, err));
    CHECK(!parseCue("FILE a BINARY\nTRACK 01 MODE2/2352\nINDEX 01 00:00:00\n", x, size, t, err));
    CHECK(!parseCue("FILE a BINARY\nTRACK 01 AUDIO\nINDEX 01 00:61:00\n", x, size, t, err));
    CHECK(!parseCue("FILE a BINARY\nTRACK 01 AUDIO\n", x, size, t, err));
    CHECK(parseCue("FILE a BINARY\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n", x, size, t, err));
    CHECK_EQ(t[0].file, std::string("/x/a"));
}

TEST(not_a_segacd_disc) {
    uint8_t blank[512] = {};
    SegaCdHeader h;
    std::string err;
    CHECK(!parseSegaCdHeader(blank, h, err));
}

TEST(cue_text_with_resolver_and_report) {
    fs::path d = tempDir("resolver");
    auto user = buildDataTrack();
    { std::ofstream f(d / "stored-under-another-name", std::ios::binary); writeRaw2352(f, user); }
    std::string stored = (d / "stored-under-another-name").string();
    std::string err;
    auto disc = Disc::fromCueText("FILE \"Track 01.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n",
        [&](const std::string& name) { return name == "Track 01.bin" ? stored : std::string(); }, err);
    CHECK(disc != nullptr);
    if (disc) {
        std::string report;
        CHECK(describeDisc(*disc, report, err));
        CHECK(report.find("target disc: yes") != std::string::npos);
        CHECK(report.find("SUB/C.BIN") != std::string::npos);
    }
    CHECK(Disc::fromCueText("FILE \"gone.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n",
        [](const std::string&) { return std::string(); }, err) == nullptr);
    CHECK(err.find("gone.bin") != std::string::npos);
    fs::remove_all(d);
}

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

TEST(reads_through_open_descriptor) {
    // Mirrors Android: the file is reachable only through an already-open descriptor.
    fs::path d = tempDir("fd");
    auto user = buildDataTrack();
    fs::path bin = d / "t1.bin";
    { std::ofstream f(bin, std::ios::binary); writeRaw2352(f, user); }
    int fd = ::open(bin.c_str(), O_RDONLY);
    CHECK(fd >= 0);
    fs::remove(bin);  // the path is gone; only the descriptor remains
    std::string err;
    auto disc = Disc::fromCueText("FILE \"t1.bin\" BINARY\nTRACK 01 MODE1/2352\nINDEX 01 00:00:00\n",
        [&](const std::string&) { return "fd:" + std::to_string(fd); }, err);
    CHECK(disc != nullptr);
    if (disc) checkVolume(*disc);
    ::close(fd);
    fs::remove_all(d);
}
#endif

// The synthetic single-BIN disc, written for tools/make_test_chd.sh.
bool writeSyntheticDisc(const std::string& dir) {
    auto user = buildDataTrack();
    std::ofstream f(fs::path(dir) / "disc.bin", std::ios::binary);
    writeRaw2352(f, user);
    writeAudio(f, 150 + 10, 0x11);
    std::ofstream(fs::path(dir) / "disc.cue") <<
        "FILE \"disc.bin\" BINARY\n"
        "  TRACK 01 MODE1/2352\n"
        "    INDEX 01 00:00:00\n"
        "  TRACK 02 AUDIO\n"
        "    INDEX 00 00:00:24\n"
        "    INDEX 01 00:02:24\n";
    return bool(f);
}

TEST(chd_image) {
    // tests/fixtures/synthetic.chd = the synthetic disc above, converted with chdman createcd.
    std::string err;
    auto disc = Disc::open(std::string(SNR_FIXTURE_DIR) + "/synthetic.chd", err);
    CHECK(disc != nullptr);
    if (!disc) { std::fprintf(stderr, "  %s\n", err.c_str()); return; }
    auto& t = disc->tracks();
    CHECK_EQ(t.size(), size_t(2));
    CHECK(t[0].mode == TrackMode::Mode1_2352);
    CHECK_EQ(t[0].startLba, 0u);
    CHECK_EQ(t[0].sectorCount, 24u);
    CHECK(t[1].mode == TrackMode::Audio);
    CHECK_EQ(t[1].startLba, 24u + 150u);
    CHECK_EQ(t[1].sectorCount, 10u);
    checkVolume(*disc);
    uint8_t frame[2352];
    CHECK(disc->readAudio(2, 9, frame, 1));
    CHECK_EQ(frame[0], uint8_t(0x11));  // little-endian, same bytes as the BIN
    CHECK_EQ(frame[1], uint8_t(0x12));
    CHECK_EQ(frame[2351], uint8_t(0x11 + 2351));
    CHECK(!disc->readAudio(2, 10, frame, 1));
}

TEST(chd_rejects_garbage) {
    fs::path d = tempDir("badchd");
    std::ofstream(d / "x.chd") << "not a chd";
    std::string err;
    CHECK(Disc::open((d / "x.chd").string(), err) == nullptr);
    CHECK(Disc::open((d / "x.iso").string(), err) == nullptr);
    fs::remove_all(d);
}

#if !defined(_WIN32)
TEST(chd_through_open_descriptor) {
    // Android passes the CHD as an open descriptor only.
    int fd = ::open((std::string(SNR_FIXTURE_DIR) + "/synthetic.chd").c_str(), O_RDONLY);
    CHECK(fd >= 0);
    std::string err;
    auto disc = Disc::openChd("fd:" + std::to_string(fd), err);
    CHECK(disc != nullptr);
    if (disc) checkVolume(*disc);
    disc.reset();
    CHECK(::lseek(fd, 0, SEEK_CUR) >= 0);  // the caller's descriptor is still open
    ::close(fd);
}
#endif

// ---- Machine: boot programs from a synthetic disc (hand-assembled test code, no game data) ----
#include "snr/segacd.h"

namespace {

void putWords(Sector& s, size_t at, std::initializer_list<uint16_t> words) {
    for (uint16_t w : words) { s[at++] = uint8_t(w >> 8); s[at++] = uint8_t(w); }
}

std::unique_ptr<Disc> machineDisc(const fs::path& d, std::vector<Sector> user) {
    { std::ofstream f(d / "m.iso", std::ios::binary); for (auto& s : user) f.write(reinterpret_cast<char*>(s.data()), 2048); }
    std::ofstream(d / "m.cue") << "FILE m.iso BINARY\nTRACK 01 MODE1/2048\nINDEX 01 00:00:00\n";
    std::string err;
    return Disc::openCue((d / "m.cue").string(), err);
}

}  // namespace

TEST(machine_boot_probe) {
    fs::path d = tempDir("machine");
    auto user = buildDataTrack();  // header: IP 0x200 + 0x600 bytes, SP 0x800 + 0x1000 bytes
    // IP at disc 0x200 -> $FF0000: moveq #5,d0; move.l d0,($FF1000).l; jmp ($000364).l
    putWords(user[0], 0x200, {0x7005, 0x23C0, 0x00FF, 0x1000, 0x4EF9, 0x0000, 0x0364});
    // SP at disc 0x800 -> $6000. Entry table at $6020: init = $6020 + $10 = $6030.
    putWords(user[1], 0x20, {0x0010, 0x0020, 0x0030, 0x0040});
    // $6030: move.w #$1234,($FF8020).l (gate array); jmp ($005F10).l (sub BIOS)
    putWords(user[1], 0x30, {0x33FC, 0x1234, 0x00FF, 0x8020, 0x4EF9, 0x0000, 0x5F10});
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;

    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));
    BootProbe p = m.probeBoot(1000);
    CHECK_EQ(p.ipLoadSize, 0x600u);
    CHECK_EQ(p.spLoadSize, 0x1000u);
    CHECK_EQ(p.spEntries[0], 0x6030u);
    CHECK_EQ(p.spEntries[3], 0x6060u);

    CHECK_EQ(p.main.instructions, uint64_t(3));
    CHECK_EQ(p.main.pc, 0x364u);
    CHECK_EQ(p.main.stopReason, std::string("BIOS call at $000364"));
    CHECK_EQ(m.mainRead8(0xFF1003), uint8_t(5));  // move.l stored d0 big-endian

    CHECK_EQ(p.sub.startPc, 0x6030u);
    CHECK_EQ(p.sub.instructions, uint64_t(2));
    CHECK_EQ(p.sub.stopReason, std::string("BIOS call at $005F10"));
    CHECK_EQ(m.mainRead8(0xA12020), uint8_t(0x12));  // gate array is shared by both CPUs
    CHECK_EQ(m.mainRead8(0xA12021), uint8_t(0x34));

    std::string report = describeBootProbe(p);
    CHECK(report.find("main CPU: start $FF0000, 3 instructions") != std::string::npos);
    fs::remove_all(d);
}

TEST(machine_stops_on_unemulated_hardware) {
    fs::path d = tempDir("machine2");
    auto user = buildDataTrack();
    // IP: move.w #$8104,($C00004).l  (a VDP register write; no VDP yet)
    putWords(user[0], 0x200, {0x33FC, 0x8104, 0x00C0, 0x0004, 0x4E71});
    putWords(user[1], 0x20, {0x0010});
    putWords(user[1], 0x30, {0x60FE});  // bra.s * (spins)
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;
    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));
    BootProbe p = m.probeBoot(500);
    CHECK_EQ(p.main.instructions, uint64_t(1));
    CHECK_EQ(p.main.stopReason, std::string("unemulated hardware access"));
    CHECK_EQ(p.main.unmapped.size(), size_t(1));
    if (!p.main.unmapped.empty()) CHECK_EQ(p.main.unmapped[0], std::string("$C00004"));
    CHECK_EQ(p.sub.instructions, uint64_t(500));
    CHECK_EQ(p.sub.stopReason, std::string("still running after the instruction limit"));
    fs::remove_all(d);
}
