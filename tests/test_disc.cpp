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


// The test programs below were assembled with GNU as (m68k-linux-gnu-as -m68000); the source
// is in the comments.

// Main: jsr $364; lea vint(pc),a1; jsr $368; move.w #$8174,$C00004 (display, V-int, DMA on);
// move.w #$1234,$A12010; move.w #$2000,sr; loop: bra.s loop
// vint: addq.w #1,$FFE020; move.b #1,$A12000 (sub level 2); rte
const std::initializer_list<uint16_t> kIp1 = {
    0x4eb9, 0x0000, 0x0364, 0x43fa, 0x001e, 0x4eb9, 0x0000, 0x0368, 0x33fc, 0x8174, 0x00c0, 0x0004,
    0x33fc, 0x1234, 0x00a1, 0x2010, 0x46fc, 0x2000, 0x60fe, 0x5279, 0x00ff, 0xe020, 0x13fc, 0x0001,
    0x00a1, 0x2000, 0x4e73};
// Sub, at $6020: entry table (init, main, int2, user), then
// init: move.b #5,$FF8004 (CDC to PRG-RAM); move.w #$1000,$FF800A ($8000 >> 3); lea readn(pc),a0;
//   ROMREADN; 1: CDCSTAT, bcs 1b; CDCREAD, bcs 1b; 2: btst #7,$FF8004 (EDT), beq 2b; CDCACK; rts
// main: jsr $5F10 (_WAITVSYNC); addq.w #1,$9000; move.w $FF8010,$FF8020; rts
// int2: addq.w #1,$9002; rts.  user: rts.  readn: dc.l 16, 1
const std::initializer_list<uint16_t> kSp1 = {
    0x0008, 0x0054, 0x006c, 0x0074, 0x13fc, 0x0005, 0x00ff, 0x8004, 0x33fc, 0x1000, 0x00ff, 0x800a,
    0x41fa, 0x005c, 0x303c, 0x0020, 0x4eb9, 0x0000, 0x5f22, 0x303c, 0x008a, 0x4eb9, 0x0000, 0x5f22,
    0x65f4, 0x303c, 0x008b, 0x4eb9, 0x0000, 0x5f22, 0x65e8, 0x0839, 0x0007, 0x00ff, 0x8004, 0x67f6,
    0x303c, 0x008d, 0x4eb9, 0x0000, 0x5f22, 0x4e75, 0x4eb9, 0x0000, 0x5f10, 0x5279, 0x0000, 0x9000,
    0x33f9, 0x00ff, 0x8010, 0x00ff, 0x8020, 0x4e75, 0x5279, 0x0000, 0x9002, 0x4e75, 0x4e75, 0x0000,
    0x0010, 0x0000, 0x0001};

uint16_t mainWord(SegaCd& m, uint32_t a) { return uint16_t(m.mainRead8(a) << 8 | m.mainRead8(a + 1)); }
uint16_t subWord(SegaCd& m, uint32_t a) { return uint16_t(m.subRead8(a) << 8 | m.subRead8(a + 1)); }

}  // namespace

TEST(machine_runs_both_cpus_with_stand_in_bios) {
    fs::path d = tempDir("machine");
    auto user = buildDataTrack();  // header: IP 0x200 + 0x600 bytes, SP 0x800 + 0x1000 bytes
    putWords(user[0], 0x200, kIp1);
    putWords(user[1], 0x20, kSp1);
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;

    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));
    RunReport r = m.run(60);
    CHECK_EQ(r.frames, 60u);
    CHECK_EQ(r.spEntries[0], 0x6028u);
    CHECK_EQ(r.spEntries[1], 0x6074u);
    CHECK_EQ(r.spEntries[2], 0x608Cu);
    CHECK(!r.main.stopped);
    CHECK(!r.sub.stopped);

    // One V-int per frame once enabled (it is enabled during the first frame).
    uint16_t vints = mainWord(m, 0xFFE020);
    CHECK(vints >= 59 && vints <= 60);
    // The sub's int2 runs once per V-int after the SP init finished its CD read (~0.31 s).
    uint16_t int2 = subWord(m, 0x9002);
    CHECK(int2 >= 30 && int2 <= 60);
    // SP main: one pass per V-blank through _WAITVSYNC.
    uint16_t passes = subWord(m, 0x9000);
    CHECK(passes >= 30 && passes <= 60);
    CHECK(r.sub.state == "waiting for V-blank (_WAITVSYNC)");
    // Sector 16 (the ISO volume descriptor) arrived in PRG-RAM at $8000 by DMA.
    CHECK_EQ(m.subRead8(0x8000), uint8_t(1));
    CHECK_EQ(m.subRead8(0x8001), uint8_t('C'));
    CHECK_EQ(m.subRead8(0x8005), uint8_t('1'));
    CHECK_EQ(r.cdReads, 1u);
    CHECK_EQ(r.sectorsRead, 1u);
    CHECK_EQ(r.cdbiosCalls[0x20], uint64_t(1));
    CHECK_EQ(r.cdbiosCalls[0x8D], uint64_t(1));
    // Main command word -> sub status word, through the gate array.
    CHECK_EQ(mainWord(m, 0xA12010), uint16_t(0x1234));
    CHECK_EQ(mainWord(m, 0xA12020), uint16_t(0x1234));
    CHECK(r.displayOn);

    std::string report = describeRun(r);
    CHECK(report.find("main: V-int handler set to $FF0026") != std::string::npos);
    CHECK(report.find("sub: CD read LBA 16, 1 sectors") != std::string::npos);
    CHECK(report.find("main: BIOS licence screen call ($364), skipped") != std::string::npos);
    CHECK(report.find("display turned on") != std::string::npos);
    CHECK(report.find("bra.s") != std::string::npos || report.find("bra") != std::string::npos);
    if (g_failures || std::getenv("SNR_SHOW_RUN")) std::fprintf(stderr, "%s", report.c_str());
    fs::remove_all(d);
}

TEST(machine_reports_where_cpus_stop) {
    fs::path d = tempDir("machine2");
    auto user = buildDataTrack();
    // Main: move.w $400000,d0 (unemulated, logged); illegal
    putWords(user[0], 0x200, {0x3039, 0x0040, 0x0000, 0x4afc});
    // Sub: entry table all -> init: jmp $3000 (BIOS area, no stand-in there)
    putWords(user[1], 0x20, {0x0008, 0x0008, 0x0008, 0x0008, 0x4ef9, 0x0000, 0x3000});
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;
    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));
    RunReport r = m.run(5);
    CHECK(r.main.stopped);
    CHECK_EQ(r.main.state, std::string("illegal instruction (vector 4) near $FF0006"));
    CHECK_EQ(r.main.unmapped.size(), size_t(1));
    if (!r.main.unmapped.empty()) CHECK(r.main.unmapped[0].find("$400000 read at pc $FF0000") == 0);
    CHECK(r.sub.stopped);
    CHECK_EQ(r.sub.state, std::string("jumped into BIOS code at $003000 (no stand-in)"));
    CHECK(r.frames <= 1u);
    if (g_failures || std::getenv("SNR_SHOW_RUN")) std::fprintf(stderr, "%s", describeRun(r).c_str());
    fs::remove_all(d);
}

TEST(machine_reads_the_pad) {
    fs::path d = tempDir("machine3");
    auto user = buildDataTrack();
    // move.b #$40,$A10009 (TH is an output); move.b #$40,$A10003 (TH high); move.b $A10003,$FF1000;
    // move.b #0,$A10003 (TH low); move.b $A10003,$FF1001; loop: bra.s loop
    putWords(user[0], 0x200, {0x13fc, 0x0040, 0x00a1, 0x0009, 0x13fc, 0x0040, 0x00a1, 0x0003, 0x13f9,
                              0x00a1, 0x0003, 0x00ff, 0x1000, 0x13fc, 0x0000, 0x00a1, 0x0003, 0x13f9,
                              0x00a1, 0x0003, 0x00ff, 0x1001, 0x60fe});
    putWords(user[1], 0x20, {0x0008, 0x0008, 0x0008, 0x0008, 0x60fe});
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;
    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));
    m.setPad(SegaCd::kPadUp | SegaCd::kPadC | SegaCd::kPadStart);
    m.runFrame();
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x5E));  // TH high: C and Up read low
    CHECK_EQ(m.mainRead8(0xFF1001), uint8_t(0x12));  // TH low: Start and Up low, bits 2-3 always low
    CHECK(m.running());
    CHECK_EQ(m.frameWidth(), 256);  // registers still zero: H32
    CHECK_EQ(m.framebuffer()[0], 0xFF000000u);

    // Sound: 44.1 kHz stereo, about 736 samples per frame, quiet with nothing playing.
    size_t frames = 0, total = 0;
    bool silent = true;
    const int16_t* pcm = m.audio(frames);
    total += frames;
    for (int f = 1; f < 60; ++f) {
        m.runFrame();
        pcm = m.audio(frames);
        CHECK(frames == 735 || frames == 736);
        // Near silence: the YM2612's DAC has a small offset even with no note playing.
        for (size_t i = 0; i < frames * 2; ++i) silent = silent && std::abs(int(pcm[i])) < 64;
        total += frames;
    }
    // 60 frames of 262 lines x 796 sub cycles at 12.5 MHz.
    CHECK_EQ(total, size_t(uint64_t(60) * 262 * 796 * 44100 / 12500000));
    CHECK(silent);
    fs::remove_all(d);
}

// Light gun: a main program that sets up port 2 for the Justifier like a gun game does, with a
// level 2 handler that stores the HV counter and counts shots seen.
//   move.b #$E0,$A1000B (port 2: /HL on, TH and TR outputs); move.b #0,$A10005 (TH low, blue gun)
//   move.w #$4EF9,$FFFD12; move.l #handler,$FFFD14 (level 2 jump slot)
//   move.w #$8B08,$C00004 (external interrupt on); move.w #$8144,$C00004 (display, mode 5)
//   move.w #$8002,$C00004 (HV latch on); move.w #$2000,sr
//   loop: move.b $A10005,$FF1000; bra.s loop
//   handler: move.w $C00008,$FF1002; addq.w #1,$FF1004; rte
TEST(machine_reads_the_light_gun) {
    fs::path d = tempDir("machine4");
    auto user = buildDataTrack();
    putWords(user[0], 0x200, {0x13fc, 0x00e0, 0x00a1, 0x000b, 0x13fc, 0x0000, 0x00a1, 0x0005, 0x33fc, 0x4ef9,
                              0x00ff, 0xfd12, 0x23fc, 0x00ff, 0x004a, 0x00ff, 0xfd14, 0x33fc, 0x8b08, 0x00c0,
                              0x0004, 0x33fc, 0x8144, 0x00c0, 0x0004, 0x33fc, 0x8002, 0x00c0, 0x0004, 0x46fc,
                              0x2000, 0x13f9, 0x00a1, 0x0005, 0x00ff, 0x1000, 0x60f4, 0x33f9, 0x00c0, 0x0008,
                              0x00ff, 0x1002, 0x5279, 0x00ff, 0x1004, 0x4e73});
    putWords(user[1], 0x20, {0x0008, 0x0008, 0x0008, 0x0008, 0x60fe});
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;
    SegaCd m;
    std::string err;
    CHECK(m.loadBootPrograms(*disc, err));

    // No gun: port 2 reads as empty (input pins high), no level 2 interrupts.
    m.runFrame();
    m.runFrame();
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x1F));
    CHECK_EQ(mainWord(m, 0xFF1004), uint16_t(0));
    CHECK(!m.gunInUse());

    // Gun aimed at (100, 50), trigger up: one interrupt per frame, HV latched at that spot.
    m.setGun(true, 100, 50, true, false);
    m.runFrame();
    m.runFrame();
    CHECK_EQ(mainWord(m, 0xFF1004), uint16_t(2));
    CHECK_EQ(mainWord(m, 0xFF1002), uint16_t(50 << 8 | 50));
    CHECK(m.gunInUse());  // /HL and the external interrupt are on
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x13));  // TH low: trigger and start up (D0, D1 high)

    // Trigger pulled at (200, 180).
    m.setGun(true, 200, 180, true, true);
    m.runFrame();
    CHECK_EQ(mainWord(m, 0xFF1004), uint16_t(3));
    CHECK_EQ(mainWord(m, 0xFF1002), uint16_t(180 << 8 | 100));
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x12));  // D0 low: trigger

    // Shot off the screen (reload): trigger reads pulled, but the gun sees no beam.
    m.setGun(true, 0, 0, false, true);
    m.runFrame();
    m.runFrame();
    CHECK_EQ(mainWord(m, 0xFF1004), uint16_t(3));
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x12));

    // The gun's Start button: D1 low.
    m.setGun(true, 0, 0, false, false, true);
    m.runFrame();
    CHECK_EQ(m.mainRead8(0xFF1000), uint8_t(0x11));
    CHECK(m.running());
    fs::remove_all(d);
}

// Backup RAM survives a restart through saveBackupRam / loadBackupRam. The SP init reads a save
// (carry -> $9100), then writes it (carry -> $9101):
//   lea name(pc),a0; lea $9000,a1; moveq #3,d0 (BRMREAD); jsr $5F16; scs $9100
//   lea name(pc),a0; lea data(pc),a1; moveq #4,d0 (BRMWRITE); jsr $5F16; scs $9101; rts
//   name: "SNRTESTSAVE", flag 0, 1 block; data: 64 x $5A
TEST(machine_keeps_backup_ram) {
    fs::path d = tempDir("machine5");
    auto user = buildDataTrack();
    putWords(user[0], 0x200, {0x60fe});
    std::vector<uint16_t> sp = {0x0008, 0x0032, 0x0032, 0x0032, 0x41fa, 0x002a, 0x43f9, 0x0000, 0x9000, 0x7003,
                                0x4eb8, 0x5f16, 0x55f9, 0x0000, 0x9100, 0x41fa, 0x0014, 0x43fa, 0x001e, 0x7004,
                                0x4eb8, 0x5f16, 0x55f9, 0x0000, 0x9101, 0x4e75, 0x534e, 0x5254, 0x4553, 0x5453,
                                0x4156, 0x4500, 0x0001};
    for (int i = 0; i < 32; ++i) sp.push_back(0x5a5a);
    size_t at = 0x20;
    for (uint16_t w : sp) { user[1][at++] = uint8_t(w >> 8); user[1][at++] = uint8_t(w); }
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;

    std::vector<uint8_t> saved;
    {
        SegaCd m;
        std::string err;
        CHECK(m.loadBootPrograms(*disc, err));
        CHECK_EQ(m.backupRamChanges(), 0u);
        m.runFrame();
        CHECK_EQ(m.subRead8(0x9100), uint8_t(0xFF));  // nothing to read yet
        CHECK_EQ(m.subRead8(0x9101), uint8_t(0x00));  // written
        CHECK_EQ(m.backupRamChanges(), 1u);
        saved = m.saveBackupRam();
        CHECK_EQ(saved.size(), size_t(8 + 2 + 11 + 1 + 2 + 4 + 64));
    }
    {
        SegaCd m;
        std::string err;
        CHECK(m.loadBootPrograms(*disc, err));
        CHECK(m.loadBackupRam(saved));
        m.runFrame();
        CHECK_EQ(m.subRead8(0x9100), uint8_t(0x00));  // found after the restart
        CHECK_EQ(m.subRead8(0x9000), uint8_t(0x5A));
        CHECK_EQ(m.subRead8(0x903F), uint8_t(0x5A));
        CHECK(m.saveBackupRam() == saved);

        // Damaged files are refused and leave the saves alone.
        std::vector<uint8_t> bad = saved;
        bad.pop_back();
        CHECK(!m.loadBackupRam(bad));
        bad = saved;
        bad[0] = 'X';
        CHECK(!m.loadBackupRam(bad));
        CHECK(!m.loadBackupRam({}));
        CHECK(m.saveBackupRam() == saved);
    }
    fs::remove_all(d);
}

// Save states: a snapshot taken mid-run, loaded into the same or a fresh machine, carries on
// exactly as the original run (RAM, picture and sound). Uses the CPU/CD test programs above.
TEST(machine_save_state_round_trip) {
    fs::path d = tempDir("machine6");
    auto user = buildDataTrack();
    putWords(user[0], 0x200, kIp1);
    putWords(user[1], 0x20, kSp1);
    auto disc = machineDisc(d, user);
    CHECK(disc != nullptr);
    if (!disc) return;
    auto fingerprint = [](SegaCd& m) {
        uint64_t h = 1469598103934665603ull;
        auto mix = [&](uint32_t v) { h = (h ^ v) * 1099511628211ull; };
        for (uint32_t a = 0xFF0000; a < 0x1000000; a += 2) mix(mainWord(m, a));
        for (uint32_t a = 0; a < 0x80000; a += 2) mix(subWord(m, a));
        const uint32_t* fb = m.framebuffer();
        for (int i = 0; i < SegaCd::kScreenWidth * SegaCd::kScreenHeight; ++i) mix(fb[i]);
        size_t n = 0;
        const int16_t* snd = m.audio(n);
        for (size_t i = 0; i < n * 2; ++i) mix(uint16_t(snd[i]));
        return h;
    };
    std::string err;
    SegaCd a;
    CHECK(a.loadBootPrograms(*disc, err));
    for (int f = 0; f < 20; ++f) a.runFrame();  // mid CD read
    std::vector<uint8_t> snap = a.saveState();
    for (int f = 0; f < 40; ++f) a.runFrame();
    uint64_t want = fingerprint(a);

    CHECK(a.loadState(snap));
    for (int f = 0; f < 40; ++f) a.runFrame();
    CHECK_EQ(fingerprint(a), want);

    SegaCd b;
    CHECK(b.loadBootPrograms(*disc, err));
    b.runFrame();
    CHECK(b.loadState(snap));
    for (int f = 0; f < 40; ++f) b.runFrame();
    CHECK_EQ(fingerprint(b), want);
    CHECK_EQ(subWord(b, 0x9002), subWord(a, 0x9002));

    // Damaged snapshots are refused and change nothing.
    std::vector<uint8_t> bad = snap;
    bad[bad.size() / 2] ^= 1;
    uint64_t before = fingerprint(b);
    CHECK(!b.loadState(bad));
    bad = snap;
    bad.resize(bad.size() - 1);
    CHECK(!b.loadState(bad));
    CHECK(!b.loadState({}));
    CHECK_EQ(fingerprint(b), before);
    fs::remove_all(d);
}
