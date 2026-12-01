#include "snr/segacd.h"

#include "cpu.h"
#include "fm.h"
#include "justifier.h"
#include "menu_finder.h"
#include "state_io.h"
#include "pcm.h"
#include "snr/iso9660.h"
#include "snr/segacd_header.h"
#include "vdp.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <set>

namespace snr {
namespace {

constexpr uint32_t kMainRamSize = 0x10000;
constexpr uint32_t kPrgRamSize = 0x80000;   // sub PRG-RAM, 512 KB
constexpr uint32_t kWordRamSize = 0x40000;  // 256 KB (2M mode)
constexpr uint32_t kSpLoad = 0x6000;
constexpr uint32_t kIpDiscStart = 0x200;    // the IP is read from this offset of the data track

// Timing (NTSC). Main 68000 at 7.67 MHz, sub 68000 at 12.5 MHz, 262 lines per frame.
constexpr uint64_t kMainPerLine = 488;
constexpr uint64_t kSubPerLine = 796;
constexpr uint64_t kVintDelay = 110;        // the V-int follows the V-blank flag by ~110 main cycles
constexpr uint64_t kInterleave = 32;        // main cycles per CPU switch
constexpr uint64_t kSubClock = 12500000;
constexpr uint64_t kSectorCycles = kSubClock / 75;   // 1x drive: 75 sectors per second
constexpr uint64_t kSeekCycles = kSubClock * 3 / 10;
constexpr uint64_t kTimerTick = 384;        // sub timer unit, 30.72 us
constexpr size_t kEventsKept = 120, kEventsFirst = 30;

// Stand-in BIOS layout. The addresses the game calls are fixed by the real BIOS; the code
// behind them is ours.
constexpr uint32_t kMainSsp = 0xFFFD00;
constexpr uint32_t kMainRte = 0x0009A4;
constexpr uint32_t kMainLicense = 0x364;    // jsr: region licence screen (skipped)
constexpr uint32_t kMainSetVint = 0x368;    // jsr: a1 = V-int handler
constexpr uint32_t kMainRestart = 0x28C;    // jmp: back to the BIOS menu
constexpr uint32_t kMainBuram = 0x70EE;     // RAM-cartridge backup RAM, reached via $FFFDAE
constexpr uint32_t kMainStubs = 0x400;      // + 4 * vector: unexpected exceptions
constexpr uint32_t kSubSsp = 0x5E80;
constexpr uint32_t kCdStat = 0x5E80;        // CDBSTAT block (the stack grows down from here)
constexpr uint32_t kVsyncFlag = 0x5EFE;
constexpr uint32_t kSubInt2 = 0x180;        // level 2 wrapper: save, jsr int2, restore, rte
constexpr uint32_t kSubRte = 0x190;
constexpr uint32_t kSubBoot = 0x200;        // jsr init; enable interrupts; loop jsr main
constexpr uint32_t kSubWaitVsync = 0x220;   // clear flag, wait until V-blank sets it
constexpr uint32_t kSubStubs = 0x400;       // + 4 * vector: unexpected exceptions
constexpr uint32_t kSetJmpTbl = 0x5F0A, kWaitVsync = 0x5F10, kBuram = 0x5F16, kCdBoot = 0x5F1C, kCdBios = 0x5F22;
constexpr uint32_t kUserCall0 = 0x5F28, kErrSlots = 0x5F40, kLevelSlots = 0x5F70, kTrapSlots = 0x5FA0;

std::string hex(uint32_t v, int digits = 6) {
    char b[16];
    std::snprintf(b, sizeof b, "$%0*X", digits, v);
    return b;
}

uint8_t bcd(uint32_t v) { return uint8_t((v / 10) << 4 | (v % 10)); }
void put16(uint8_t* p, uint16_t v) { p[0] = uint8_t(v >> 8); p[1] = uint8_t(v); }
void put32(uint8_t* p, uint32_t v) { put16(p, uint16_t(v >> 16)); put16(p + 2, uint16_t(v)); }
uint16_t get16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }
uint32_t bcdTime(uint32_t lba) {  // absolute or relative frame count -> mm ss ff 00
    return uint32_t(bcd(lba / 75 / 60)) << 24 | uint32_t(bcd(lba / 75 % 60)) << 16 | uint32_t(bcd(lba % 75)) << 8;
}

const char* cdbiosName(int fn) {
    switch (fn) {
        case 0x02: return "MSCSTOP";
        case 0x03: return "MSCPAUSEON";
        case 0x04: return "MSCPAUSEOFF";
        case 0x08: return "ROMPAUSEON";
        case 0x09: return "ROMPAUSEOFF";
        case 0x10: return "DRVINIT";
        case 0x11: return "MSCPLAY";
        case 0x12: return "MSCPLAY1";
        case 0x13: return "MSCPLAYR";
        case 0x17: return "ROMREAD";
        case 0x18: return "ROMSEEK";
        case 0x20: return "ROMREADN";
        case 0x21: return "ROMREADE";
        case 0x80: return "CDBCHK";
        case 0x81: return "CDBSTAT";
        case 0x83: return "CDBTOCREAD";
        case 0x84: return "CDBPAUSE";
        case 0x85: return "FDRSET";
        case 0x86: return "FDRCHG";
        case 0x87: return "CDCSTART";
        case 0x88: return "CDCSTARTP";
        case 0x89: return "CDCSTOP";
        case 0x8A: return "CDCSTAT";
        case 0x8B: return "CDCREAD";
        case 0x8C: return "CDCTRN";
        case 0x8D: return "CDCACK";
        case 0x95: return "LEDSET";
        default: return "?";
    }
}

const char* vectorName(int v) {
    switch (v) {
        case 2: return "bus error";
        case 3: return "address error";
        case 4: return "illegal instruction";
        case 5: return "divide by zero";
        case 6: return "CHK";
        case 7: return "TRAPV";
        case 8: return "privilege violation";
        case 9: return "trace";
        case 10: return "line A opcode";
        case 11: return "line F opcode";
        case 24: return "spurious interrupt";
        default: break;
    }
    if (v >= 25 && v <= 31) return "interrupt";
    if (v >= 32 && v <= 47) return "TRAP";
    return "exception";
}

const char* errSlotName(uint32_t a) {
    static const char* names[] = {"_ADRERR", "_CODERR", "_DEVERR", "_CHKERR", "_TRAPERR",
                                  "_SPVERR", "_TRACE", "_NOCOD0", "_NOCOD1"};
    uint32_t i = (a - kErrSlots) / 6;
    return i < 9 ? names[i] : "?";
}

}  // namespace

struct SegaCd::Impl {
    // ---------------------------------------------------------------- state
    const Disc* disc = nullptr;
    IsoVolume iso;
    bool haveIso = false;

    std::vector<uint8_t> mainRom = std::vector<uint8_t>(0x20000);
    std::vector<uint8_t> mainRam = std::vector<uint8_t>(kMainRamSize);
    std::vector<uint8_t> prgRam = std::vector<uint8_t>(kPrgRamSize);
    std::vector<uint8_t> wordRam = std::vector<uint8_t>(kWordRamSize);
    std::vector<uint8_t> z80Ram = std::vector<uint8_t>(0x2000);
    Pcm pcm;
    uint64_t pcmTime = 0;  // sub CPU time the PCM chip has run to
    std::vector<int16_t> pcmOut;    // PCM samples made this frame (stereo, chip rate)
    std::vector<int16_t> audioOut;  // the frame's mixed sound (stereo, kAudioRate)
    uint64_t audioFrac = 0;         // carries the fraction of a sample between frames
    float pcmLp[2][2] = {};         // PCM smoothing filter state: [stage][channel]
    // CD audio sectors read ahead for playback.
    std::vector<uint8_t> cddaBuf;
    uint32_t cddaBufLba = 0, cddaBufCount = 0;
    std::vector<uint8_t> backupRam = std::vector<uint8_t>(0x2000);
    Vdp vdp;

    struct GateArray {
        bool ifl2 = false;
        uint8_t resetReg = 0x01;   // SRES = 1 (sub running), SBRQ = 0
        uint8_t wp = 0;            // PRG-RAM write protect
        uint8_t bank = 0;          // PRG-RAM bank seen by the main CPU at $020000
        bool ret = true;           // 2M mode: Word RAM belongs to the main CPU
        bool dmna = false;
        bool mode1m = false;
        uint8_t pm = 0;
        uint8_t dd = 0;            // CDC transfer destination
        bool edt = false, dsr = false;
        uint8_t cdcRegAddr = 0;
        uint16_t dmaAddr = 0;
        uint16_t hintVector = 0xFD0C;
        uint8_t mainFlag = 0, subFlag = 0;
        uint8_t comCmd[16] = {};
        uint8_t comStat[16] = {};
        uint8_t timer = 0;
        uint8_t intMask = 0x04;    // level 2 enabled, as the BIOS leaves it
        uint8_t led = 0;
        uint8_t fontColor = 0;
        uint16_t fontBits = 0;
        uint64_t stopwatchBase = 0;
        uint8_t other[0x200] = {};
    } ga;
    uint8_t subPending = 0;        // bit n: level n interrupt pending
    uint64_t timerPeriod = 0, timerNext = 0;

    struct Cdc {
        bool reading = false;
        uint32_t lba = 0, remaining = 0, lastLba = 0xFFFFFFFF;
        uint64_t readyAt = 0;
        bool bufValid = false;
        uint8_t buf[2048] = {};
        uint8_t header[4] = {};
        uint32_t hostPos = 0;
    } cdc;

    struct Cdda {
        bool playing = false, paused = false;
        int track = 0;
        int fn = 0;                // MSCPLAY / MSCPLAY1 / MSCPLAYR
        uint32_t startLba = 0, endLba = 0, trackStart = 0;
        uint32_t pos = 0;          // position when (re)started or paused
        uint64_t since = 0;        // sub time of that position
    } cdda;

    struct BramFile {
        uint8_t name[11];
        uint8_t flag;
        uint16_t blocks;
        std::vector<uint8_t> data;
    };
    std::vector<BramFile> bramFiles;
    uint32_t bramChanges = 0;      // counts writes, deletes and formats, so the app knows to save

    bool z80BusReq = false;
    uint8_t ioData[3] = {}, ioCtrl[3] = {};
    uint8_t pad = 0;               // buttons held, SegaCd::kPad* bits
    Justifier gun;                 // light gun in port 2 (host input: kept across resets)
    bool gunWasInUse = false;
    MenuFinder menuFinder;         // looks for the menu cursor in RAM (for tapping menus)
    std::vector<uint32_t> fb = std::vector<uint32_t>(size_t(SegaCd::kScreenWidth) * SegaCd::kScreenHeight, 0xFF000000u);
    int fbWidth = 320;
    uint64_t psgWrites = 0;
    Fm fm;
    std::vector<int16_t> fmOut;  // FM samples made this frame (stereo, chip rate)

    // Scheduling.
    uint64_t mainTime = 0, subTime = 0;
    uint64_t lineStartMain = 0;
    uint64_t vintAt = 0;
    bool vintArmed = false;
    bool mainYield = false;
    uint32_t frame = 0;
    int line = 0;
    bool lastDisplay = false;

    // Reporting.
    RunReport rep;
    std::array<uint32_t, 16> ring[2] = {};
    size_t ringPos[2] = {};
    std::set<uint32_t> seen[2];
    // Recent data reads per CPU (not instruction fetches), to see what a waiting CPU polls.
    struct Read {
        uint32_t addr, pc;
        uint16_t value;
    };
    std::array<Read, 1024> reads[2] = {};
    size_t readPos[2] = {};
    void noteRead(bool isMain, uint32_t a, uint16_t v) {
        Cpu& cpu = isMain ? mainCpu : subCpu;
        uint32_t pc = cpu.getPC0() & 0xFFFFFF;
        if (a >= pc && a < pc + 12) return;  // the instruction's own words
        int k = isMain ? 0 : 1;
        reads[k][readPos[k]++ & 1023] = Read{a & 0xFFFFFF, pc, v};
    }
    // The addresses read most often lately, with the last value and reader.
    std::string pollSummary(bool isMain) const {
        int k = isMain ? 0 : 1;
        size_t n = std::min<size_t>(readPos[k], 1024);
        std::map<uint32_t, std::pair<int, size_t>> count;  // addr -> (reads, latest index)
        for (size_t i = readPos[k] - n; i < readPos[k]; ++i) {
            auto& e = count[reads[k][i & 1023].addr];
            e.first++;
            e.second = i;
        }
        std::vector<std::pair<int, uint32_t>> top;
        for (auto& [a, e] : count) top.push_back({e.first, a});
        std::sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.first > y.first; });
        std::string s;
        char b[80];
        for (size_t i = 0; i < top.size() && i < 10; ++i) {
            const Read& r = reads[k][count[top[i].second].second & 1023];
            std::snprintf(b, sizeof b, "    %s x%d = %04X (pc %s)\n", hex(r.addr).c_str(), top[i].first,
                          unsigned(r.value), hex(r.pc).c_str());
            s += b;
        }
        return s.empty() ? "    none\n" : s;
    }
    std::set<std::string> onceEvents;

    struct CpuBus final : Bus {
        Impl* m = nullptr;
        bool isMain = true;
        uint8_t read8(uint32_t a) override {
            uint8_t v = isMain ? m->mainRead8(a) : m->subRead8(a);
            m->noteRead(isMain, a, v);
            return v;
        }
        uint16_t read16(uint32_t a) override {
            uint16_t v = isMain ? m->mainRead16(a) : m->subRead16(a);
            m->noteRead(isMain, a, v);
            return v;
        }
        void write8(uint32_t a, uint8_t v) override { isMain ? m->mainWrite8(a, v) : m->subWrite8(a, v); }
        void write16(uint32_t a, uint16_t v) override { isMain ? m->mainWrite16(a, v) : m->subWrite16(a, v); }
        uint16_t peek16(uint32_t a) override { return isMain ? m->mainPeek16(a) : m->subPeek16(a); }
        void interruptAcknowledged(int level) override { isMain ? m->mainAck(level) : m->subAck(level); }
    };
    CpuBus mainBus, subBus;
    Cpu mainCpu{mainBus}, subCpu{subBus};

    Impl() {
        mainBus.m = this; mainBus.isMain = true;
        subBus.m = this; subBus.isMain = false;
        menuFinder.setRegions({{"main", 0xFF0000, mainRam.data(), mainRam.size()},
                               {"sub", 0x000000, prgRam.data(), prgRam.size()},
                               {"word", 0x080000, wordRam.data(), wordRam.size()}});
        vdp.dmaRead = [this](uint32_t a) { return mainPeek16(a); };
        vdp.regWritten = [this](int r, uint8_t v) {
            if (line < Vdp::kActiveLines && video.changes.size() < 32) {
                char b[24];
                std::snprintf(b, sizeof b, "L%d R%d=%02X", line, r, v);
                video.changes.push_back(b);
            }
        };
    }

    // What the video did during one frame, for reports (the picture's text box needs
    // mid-frame register changes made from H-ints).
    struct VideoFrame {
        uint8_t regs[24] = {};             // registers at the start of the frame
        std::vector<std::string> changes;  // register writes during active lines
        uint32_t hints = 0;                // H-ints the main CPU took
        uint32_t activeWrites[3] = {};     // VRAM / CRAM / VSRAM writes during active lines
    };
    VideoFrame video, lastVideo;

    // ---------------------------------------------------------------- reporting helpers
    void event(const char* fmt, ...) {
        char b[160];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(b, sizeof b, fmt, ap);
        va_end(ap);
        char line[200];
        std::snprintf(line, sizeof line, "f%-5u %s", frame, b);
        // Keep the first events (boot) and the latest ones (where a long run ended up).
        if (rep.events.size() >= kEventsKept) {
            rep.events.erase(rep.events.begin() + kEventsFirst);
            ++rep.eventsDropped;
        }
        rep.events.push_back(line);
    }
    // Logs an event only the first time this key is seen.
    bool firstTime(const std::string& key) { return onceEvents.insert(key).second; }

    void unmapped(bool isMain, uint32_t a, bool write) {
        CpuReport& c = isMain ? rep.main : rep.sub;
        if (!seen[isMain ? 0 : 1].insert(a).second || c.unmapped.size() >= 8) return;
        uint32_t pc = isMain ? mainCpu.getPC0() : subCpu.getPC0();
        c.unmapped.push_back(hex(a) + (write ? " write" : " read") + " at pc " + hex(pc));
    }

    void stop(bool isMain, const std::string& why) {
        CpuReport& c = isMain ? rep.main : rep.sub;
        if (c.stopped) return;
        c.stopped = true;
        c.state = why;
        event("%s CPU stopped: %s", isMain ? "main" : "sub", why.c_str());
    }

    // ---------------------------------------------------------------- interrupts
    void updateMainIpl() { mainCpu.setIPL(uint8_t(vdp.irqLevel())); }
    void updateSubIpl() {
        uint8_t p = subPending & ga.intMask & 0x7E;
        int level = 0;
        for (int l = 6; l >= 1; --l)
            if (p & (1 << l)) { level = l; break; }
        subCpu.setIPL(uint8_t(level));
    }
    void mainAck(int level) {
        if (level == 4) ++video.hints;
        vdp.acknowledge(level);
        updateMainIpl();
    }
    void subAck(int level) {
        subPending &= uint8_t(~(1 << level));
        if (level == 2) ga.ifl2 = false;
        updateSubIpl();
    }

    // ---------------------------------------------------------------- main CPU memory
    uint8_t* prgWindow(uint32_t a) { return &prgRam[(ga.bank * 0x20000u + (a - 0x020000)) & (kPrgRamSize - 1)]; }

    uint16_t mainPeek16(uint32_t a) {
        a &= 0xFFFFFE;
        if (a < 0x020000) {
            if (a == 0x70) return 0xFFFF;              // level 4 vector high word
            if (a == 0x72) return ga.hintVector;       // ... low word comes from the gate array
            return get16(&mainRom[a]);
        }
        if (a < 0x040000) return get16(prgWindow(a));
        if (a >= 0x200000 && a < 0x240000) return get16(&wordRam[a - 0x200000]);
        if (a >= 0xE00000) return get16(&mainRam[a & 0xFFFF]);
        return 0;
    }

    uint8_t ioRead8(uint32_t a) {
        int r = (a >> 1) & 0xF;
        if (r == 0) return 0x80;  // overseas, NTSC, Mega CD attached
        if (r >= 1 && r <= 3) {
            int p = r - 1;
            uint8_t in = 0x7F;  // nothing pressed / nothing connected
            if (p == 0) {
                // 3-button pad, active low. TH high: C B R L D U. TH low: Start A 0 0 D U.
                bool th = (ioCtrl[0] & 0x40) ? (ioData[0] & 0x40) : true;
                uint8_t held;
                if (th) held = uint8_t((pad & 0x0F) | ((pad & SegaCd::kPadB) ? 0x10 : 0) | ((pad & SegaCd::kPadC) ? 0x20 : 0));
                else held = uint8_t((pad & 0x03) | ((pad & SegaCd::kPadA) ? 0x10 : 0) | ((pad & SegaCd::kPadStart) ? 0x20 : 0));
                in = th ? uint8_t(0x7F & ~held) : uint8_t(0x33 & ~held);
            } else if (p == 1 && gun.connected) {
                in = gun.read(uint8_t(ioData[1] & ioCtrl[1]));
            }
            return uint8_t((ioData[p] & ioCtrl[p] & 0x7F) | (in & ~ioCtrl[p] & 0x7F) | (ioData[p] & 0x80));
        }
        if (r >= 4 && r <= 6) return ioCtrl[r - 4];
        return 0;
    }
    void ioWrite8(uint32_t a, uint8_t v) {
        int r = (a >> 1) & 0xF;
        if (r >= 1 && r <= 3) ioData[r - 1] = v;
        else if (r >= 4 && r <= 6) ioCtrl[r - 4] = v;
    }

    uint8_t z80Read8(uint32_t a) {
        uint32_t o = a & 0xFFFF;
        if (o < 0x4000) return z80Ram[o & 0x1FFF];
        if (o < 0x6000) return fm.read(o & 3, mainTime);  // YM2612 status
        return 0xFF;
    }
    void z80Write8(uint32_t a, uint8_t v) {
        uint32_t o = a & 0xFFFF;
        if (o < 0x4000) z80Ram[o & 0x1FFF] = v;
        else if (o < 0x6000) fm.write(o & 3, v, mainTime);  // the main CPU drives the FM chip
    }

    uint16_t hostWord(bool isMain) {
        if (ga.dd != (isMain ? 2 : 3) || !ga.dsr || !cdc.bufValid || cdc.hostPos >= 2048) return 0;
        uint16_t w = get16(&cdc.buf[cdc.hostPos]);
        cdc.hostPos += 2;
        if (cdc.hostPos >= 2048) ga.edt = true;
        return w;
    }

    uint16_t stopwatch() const { return uint16_t(((subTime - ga.stopwatchBase) / kTimerTick) & 0xFFF); }

    uint8_t mainGaRead8(uint32_t o) {
        switch (o) {
            case 0x00: return uint8_t((ga.intMask & 0x04 ? 0x80 : 0) | (ga.ifl2 ? 1 : 0));
            case 0x01: return ga.resetReg;
            case 0x02: return ga.wp;
            case 0x03: return uint8_t(ga.bank << 6 | (ga.mode1m ? 4 : 0) | (ga.dmna ? 2 : 0) | (ga.ret ? 1 : 0));
            case 0x04: return uint8_t((ga.edt ? 0x80 : 0) | (ga.dsr ? 0x40 : 0) | ga.dd);
            case 0x06: return uint8_t(ga.hintVector >> 8);
            case 0x07: return uint8_t(ga.hintVector);
            case 0x0C: return uint8_t(stopwatch() >> 8);
            case 0x0D: return uint8_t(stopwatch());
            case 0x0E: return ga.mainFlag;
            case 0x0F: return ga.subFlag;
            default: break;
        }
        if (o >= 0x10 && o < 0x20) return ga.comCmd[o - 0x10];
        if (o >= 0x20 && o < 0x30) return ga.comStat[o - 0x20];
        return 0;
    }
    void mainGaWrite8(uint32_t o, uint8_t v) {
        switch (o) {
            case 0x00:
                if ((v & 1) && (ga.intMask & 0x04)) {
                    if (firstTime("ifl2")) event("main raised the sub CPU's level 2 interrupt");
                    ga.ifl2 = true;
                    subPending |= 0x04;
                    updateSubIpl();
                    mainYield = true;  // let the sub answer right away, as it would on hardware
                }
                return;
            case 0x01: ga.resetReg = v & 3; return;
            case 0x02: ga.wp = v; return;
            case 0x03:
                ga.bank = uint8_t(v >> 6);
                if (!ga.mode1m && (v & 2)) { ga.dmna = true; ga.ret = false; }  // Word RAM to the sub
                return;
            case 0x06: ga.hintVector = uint16_t((ga.hintVector & 0x00FF) | v << 8); return;
            case 0x07: ga.hintVector = uint16_t((ga.hintVector & 0xFF00) | v); return;
            case 0x0E: case 0x0F: ga.mainFlag = v; return;  // the low byte strobe is ignored
            default: break;
        }
        if (o >= 0x10 && o < 0x20) ga.comCmd[o - 0x10] = v;
    }

    uint16_t mainRead16(uint32_t a) {
        a &= 0xFFFFFE;
        if (a < 0x040000 || (a >= 0x200000 && a < 0x240000) || a >= 0xE00000) return mainPeek16(a);
        if (a >= 0xC00000 && a < 0xC00020) {
            uint32_t o = a & 0x1F;
            if (o < 4) return vdp.readData();
            if (o < 8) return vdp.readControl();
            if (o < 0x10) return vdp.hvCounter(int(mainTime - lineStartMain), int(kMainPerLine));
            return 0;
        }
        if (a >= 0xA12000 && a < 0xA12040) {
            uint32_t o = a & 0x3F;
            if (o == 0x08) return hostWord(true);
            return uint16_t(mainGaRead8(o) << 8 | mainGaRead8(o + 1));
        }
        if (a >= 0xA00000 && a < 0xA10000) { uint8_t b = z80Read8(a); return uint16_t(b << 8 | b); }
        if (a >= 0xA10000 && a < 0xA10020) { uint8_t b = ioRead8(a | 1); return uint16_t(b << 8 | b); }
        if (a == 0xA11100) return z80BusReq ? 0x0000 : 0x0100;
        if (a == 0xA11200 || (a >= 0xA13000 && a < 0xA13100) || (a >= 0xA14000 && a < 0xA14004)) return 0;
        unmapped(true, a, false);
        return 0;
    }
    uint8_t mainRead8(uint32_t a) {
        if (a >= 0xC00000 && a < 0xC00020) {
            uint32_t o = a & 0x1F;
            if (o >= 0x10) return 0xFF;
            uint16_t w = mainRead16(a);
            return (a & 1) ? uint8_t(w) : uint8_t(w >> 8);
        }
        if (a >= 0xA12000 && a < 0xA12040) return mainGaRead8(a & 0x3F);
        if (a >= 0xA00000 && a < 0xA10000) return z80Read8(a);
        if (a >= 0xA10000 && a < 0xA10020) return ioRead8(a);
        if (a == 0xA11100) return z80BusReq ? 0 : 1;
        if (a == 0xA11101 || a == 0xA11200 || a == 0xA11201) return 0;
        uint16_t w = mainRead16(a);
        return (a & 1) ? uint8_t(w) : uint8_t(w >> 8);
    }

    void mainWrite16(uint32_t a, uint16_t v) {
        a &= 0xFFFFFE;
        if (a < 0x020000) return;  // ROM
        if (a < 0x040000) { put16(prgWindow(a), v); return; }
        if (a >= 0x200000 && a < 0x240000) { put16(&wordRam[a - 0x200000], v); return; }
        if (a >= 0xE00000) { put16(&mainRam[a & 0xFFFF], v); return; }
        if (a >= 0xC00000 && a < 0xC00020) {
            uint32_t o = a & 0x1F;
            if (o < 4) vdp.writeData(v);
            else if (o < 8) {
                vdp.writeControl(v);
                if (vdp.takeLatchRequest())
                    vdp.setHvLatch(0x10000 | vdp.hvCounter(int(mainTime - lineStartMain), int(kMainPerLine)));
                updateMainIpl();
            }
            else if (o >= 0x10) ++psgWrites;
            return;
        }
        if (a >= 0xA12000 && a < 0xA12040) {
            uint32_t o = a & 0x3F;
            if (o == 0x0E) { ga.mainFlag = uint8_t(v >> 8); return; }
            mainGaWrite8(o, uint8_t(v >> 8));
            mainGaWrite8(o + 1, uint8_t(v));
            return;
        }
        if (a >= 0xA00000 && a < 0xA10000) { z80Write8(a, uint8_t(v >> 8)); return; }
        if (a >= 0xA10000 && a < 0xA10020) { ioWrite8(a | 1, uint8_t(v)); return; }
        if (a == 0xA11100) { z80BusReq = v & 0x100; return; }
        if (a == 0xA11200 || (a >= 0xA13000 && a < 0xA13100) || (a >= 0xA14000 && a < 0xA14004)) return;
        unmapped(true, a, true);
    }
    void mainWrite8(uint32_t a, uint8_t v) {
        if (a >= 0xC00000 && a < 0xC00020) {
            uint32_t o = a & 0x1F;
            if (o >= 0x10) { ++psgWrites; return; }
            mainWrite16(a, uint16_t(v << 8 | v));
            return;
        }
        if (a >= 0xA12000 && a < 0xA12040) { mainGaWrite8(a & 0x3F, v); return; }
        if (a >= 0xA00000 && a < 0xA10000) { z80Write8(a, v); return; }
        if (a >= 0xA10000 && a < 0xA10020) { ioWrite8(a, v); return; }
        if (a == 0xA11100) { z80BusReq = v & 1; return; }
        if (a == 0xA11101 || a == 0xA11200 || a == 0xA11201) return;
        if (a < 0x020000) return;
        if (a < 0x040000) { *prgWindow(a) = v; return; }
        if (a >= 0x200000 && a < 0x240000) { wordRam[a - 0x200000] = v; return; }
        if (a >= 0xE00000) { mainRam[a & 0xFFFF] = v; return; }
        if ((a >= 0xA13000 && a < 0xA13100) || (a >= 0xA14000 && a < 0xA14004)) return;
        unmapped(true, a, true);
    }

    // ---------------------------------------------------------------- sub CPU memory
    uint16_t subPeek16(uint32_t a) {
        a &= 0xFFFFFE;
        if (a < kPrgRamSize) return get16(&prgRam[a]);
        if (a >= 0x080000 && a < 0x0C0000) return get16(&wordRam[a - 0x080000]);
        return 0;
    }

    // Brings the PCM chip up to the sub CPU's time, so the play positions it reports are current.
    void pcmSync() {
        uint64_t n = (subTime - pcmTime) / Pcm::kCyclesPerSample;
        if (!n) return;
        pcm.run(n, &pcmOut);
        pcmTime += n * Pcm::kCyclesPerSample;
    }
    uint8_t pcmRead8(uint32_t a) {
        pcmSync();
        return pcm.read((a >> 1) & 0x1FFF);
    }
    void pcmWrite8(uint32_t a, uint8_t v) {
        pcmSync();
        pcm.write((a >> 1) & 0x1FFF, v);
    }

    uint8_t subGaRead8(uint32_t o) {
        switch (o) {
            case 0x00: return ga.led;
            case 0x01: return 0x01;
            case 0x02: return ga.wp;
            case 0x03: return uint8_t(ga.pm | (ga.mode1m ? 4 : 0) | (ga.dmna ? 2 : 0) | (ga.ret ? 1 : 0));
            case 0x04: return uint8_t((ga.edt ? 0x80 : 0) | (ga.dsr ? 0x40 : 0) | ga.dd);
            case 0x05: return ga.cdcRegAddr;
            case 0x06: case 0x07: return 0;
            case 0x0A: return uint8_t(ga.dmaAddr >> 8);
            case 0x0B: return uint8_t(ga.dmaAddr);
            case 0x0C: return uint8_t(stopwatch() >> 8);
            case 0x0D: return uint8_t(stopwatch());
            case 0x0E: return ga.mainFlag;
            case 0x0F: return ga.subFlag;
            case 0x30: return 0;
            case 0x31: return ga.timer;
            case 0x32: return 0;
            case 0x33: return ga.intMask;
            case 0x4C: return 0;
            case 0x4D: return ga.fontColor;
            case 0x4E: return uint8_t(ga.fontBits >> 8);
            case 0x4F: return uint8_t(ga.fontBits);
            default: break;
        }
        if (o >= 0x10 && o < 0x20) return ga.comCmd[o - 0x10];
        if (o >= 0x20 && o < 0x30) return ga.comStat[o - 0x20];
        if (o >= 0x50 && o < 0x58) {
            // Font: each of 4 bits picks the high (1) or low (0) nibble of the color byte.
            int w = int(o - 0x50) >> 1;
            uint32_t bits = (ga.fontBits >> (12 - 4 * w)) & 0xF;
            uint16_t data = 0;
            for (int b = 3; b >= 0; --b)
                data = uint16_t(data << 4 | ((bits >> b) & 1 ? ga.fontColor >> 4 : ga.fontColor & 0xF));
            return (o & 1) ? uint8_t(data) : uint8_t(data >> 8);
        }
        return ga.other[o & 0x1FF];
    }
    void subMemoryMode(uint8_t v) {
        ga.pm = v & 0x18;
        bool m1 = v & 4;
        if (m1 && !ga.mode1m && firstTime("1m")) event("sub switched Word RAM to 1M mode (not emulated)");
        ga.mode1m = m1;
        if (!ga.mode1m && (v & 1)) { ga.ret = true; ga.dmna = false; }  // Word RAM back to the main CPU
    }
    void setTimer(uint8_t v) {
        ga.timer = v;
        timerPeriod = v ? (uint64_t(v) + 1) * kTimerTick : 0;
        timerNext = subTime + timerPeriod;
    }
    void setIntMask(uint8_t v) {
        ga.intMask = v;
        if (!(v & 0x02)) subPending &= uint8_t(~0x02);
        updateSubIpl();
    }
    void setCdcMode(uint8_t v) {
        ga.dd = v & 7;
        ga.edt = ga.dsr = false;
        ga.dmaAddr = 0;
        cdc.hostPos = 0;
    }
    void subGaWrite8(uint32_t o, uint8_t v) {
        switch (o) {
            case 0x00: ga.led = v; return;
            case 0x01: return;
            case 0x02: case 0x03: subMemoryMode(v); return;
            case 0x04: setCdcMode(v); return;
            case 0x05: ga.cdcRegAddr = v & 0x1F; return;
            case 0x06: case 0x07: return;
            case 0x08: case 0x09: return;
            case 0x0A: case 0x0B: ga.dmaAddr = uint16_t(v << 8 | v); return;
            case 0x0C: case 0x0D: ga.stopwatchBase = subTime; return;
            case 0x0E: case 0x0F: ga.subFlag = v; return;
            case 0x30: case 0x31: setTimer(v); return;
            case 0x32: return;
            case 0x33: setIntMask(v); return;
            case 0x4C: case 0x4D: ga.fontColor = v; return;
            case 0x4E: ga.fontBits = uint16_t((ga.fontBits & 0x00FF) | v << 8); return;
            case 0x4F: ga.fontBits = uint16_t((ga.fontBits & 0xFF00) | v); return;
            default: break;
        }
        if (o >= 0x10 && o < 0x20) return;  // main CPU's command words: read-only here
        if (o >= 0x20 && o < 0x30) { ga.comStat[o - 0x20] = v; return; }
        ga.other[o & 0x1FF] = v;
    }

    uint16_t subRead16(uint32_t a) {
        a &= 0xFFFFFE;
        if (a < kPrgRamSize || (a >= 0x080000 && a < 0x0C0000)) return subPeek16(a);
        if (a >= 0xFF8000) {
            uint32_t o = a & 0x1FF;
            if (o == 0x08) return hostWord(false);
            return uint16_t(subGaRead8(o) << 8 | subGaRead8(o + 1));
        }
        if (a >= 0xFF0000) return pcmRead8(a | 1);
        if (a >= 0xFE0000 && a < 0xFF0000) return backupRam[(a >> 1) & 0x1FFF];
        unmapped(false, a, false);
        return 0;
    }
    uint8_t subRead8(uint32_t a) {
        if (a < kPrgRamSize) return prgRam[a];
        if (a >= 0x080000 && a < 0x0C0000) return wordRam[a - 0x080000];
        if (a >= 0xFF8000) return subGaRead8(a & 0x1FF);
        if (a >= 0xFF0000) return (a & 1) ? pcmRead8(a) : 0;
        if (a >= 0xFE0000) return (a & 1) ? backupRam[(a >> 1) & 0x1FFF] : 0;
        unmapped(false, a, false);
        return 0;
    }
    void subWrite16(uint32_t a, uint16_t v) {
        a &= 0xFFFFFE;
        if (a < kPrgRamSize) { put16(&prgRam[a], v); return; }
        if (a >= 0x080000 && a < 0x0C0000) { put16(&wordRam[a - 0x080000], v); return; }
        if (a >= 0xFF8000) {
            uint32_t o = a & 0x1FF;
            switch (o) {
                case 0x02: subMemoryMode(uint8_t(v)); return;
                case 0x04: setCdcMode(uint8_t(v >> 8)); ga.cdcRegAddr = v & 0x1F; return;
                case 0x0A: ga.dmaAddr = v; return;
                case 0x0E: ga.subFlag = uint8_t(v); return;
                case 0x30: setTimer(uint8_t(v)); return;
                case 0x32: setIntMask(uint8_t(v)); return;
                case 0x4C: ga.fontColor = uint8_t(v); return;
                case 0x4E: ga.fontBits = v; return;
                default:
                    subGaWrite8(o, uint8_t(v >> 8));
                    subGaWrite8(o + 1, uint8_t(v));
                    return;
            }
        }
        if (a >= 0xFF0000) { pcmWrite8(a | 1, uint8_t(v)); return; }
        if (a >= 0xFE0000) { backupRam[(a >> 1) & 0x1FFF] = uint8_t(v); return; }
        unmapped(false, a, true);
    }
    void subWrite8(uint32_t a, uint8_t v) {
        if (a < kPrgRamSize) { prgRam[a] = v; return; }
        if (a >= 0x080000 && a < 0x0C0000) { wordRam[a - 0x080000] = v; return; }
        if (a >= 0xFF8000) { subGaWrite8(a & 0x1FF, v); return; }
        if (a >= 0xFF0000) { if (a & 1) pcmWrite8(a, v); return; }
        if (a >= 0xFE0000) { if (a & 1) backupRam[(a >> 1) & 0x1FFF] = v; return; }
        unmapped(false, a, true);
    }

    uint32_t subLong(uint32_t a) { return uint32_t(subRead16(a)) << 16 | subRead16(a + 2); }

    // ---------------------------------------------------------------- stand-in BIOS: build
    void buildBios(const uint32_t sp[4]) {
        std::fill(mainRom.begin(), mainRom.end(), 0);
        uint8_t* r = mainRom.data();
        put32(r + 0, kMainSsp);
        put32(r + 4, 0xFF0000);
        for (int v = 2; v < 64; ++v) {
            put32(r + 4 * v, kMainStubs + 4 * v);
            put16(r + kMainStubs + 4 * v, 0x4E75);
        }
        put32(r + 0x68, 0xFFFD12);  // level 2 -> RAM jump slot
        put32(r + 0x78, 0xFFFD06);  // level 6 (V-int) -> RAM jump slot; level 4 comes from $A12006
        put16(r + kMainRte, 0x4E73);
        for (uint32_t a : {kMainLicense, kMainSetVint, kMainRestart, kMainBuram}) put16(r + a, 0x4E75);
        for (uint32_t s = 0xFD06; s < 0xFD7E; s += 6) {
            put16(&mainRam[s], 0x4EF9);
            put32(&mainRam[s + 2], kMainRte);
        }
        put16(&mainRam[0xFDAE], 0x4EF9);
        put32(&mainRam[0xFDB0], kMainBuram);

        uint8_t* p = prgRam.data();
        std::fill(p, p + kSpLoad, 0);
        put32(p + 0, kSubSsp);
        put32(p + 4, kSubBoot);
        for (int v = 2; v < 64; ++v) {
            put32(p + 4 * v, kSubStubs + 4 * v);
            put16(p + kSubStubs + 4 * v, 0x4E75);
        }
        for (int lv = 1; lv <= 7; ++lv) put32(p + 4 * (24 + lv), kLevelSlots + 6 * lv);
        for (int t = 0; t < 16; ++t) put32(p + 4 * (32 + t), kTrapSlots + 6 * t);
        auto slot = [&](uint32_t at, uint32_t to) { put16(p + at, 0x4EF9); put32(p + at + 2, to); };
        for (int lv = 1; lv <= 7; ++lv) slot(kLevelSlots + 6 * lv, lv == 2 ? kSubInt2 : kSubRte);
        for (int t = 0; t < 16; ++t) slot(kTrapSlots + 6 * t, kSubStubs + 4 * (32 + t));
        for (int i = 0; i < 4; ++i) slot(kUserCall0 + 6 * i, sp[i]);
        slot(kWaitVsync, kSubWaitVsync);
        for (uint32_t a : {kSetJmpTbl, kBuram, kCdBoot, kCdBios}) put16(p + a, 0x4E75);
        // Level 2: movem.l d0-d7/a0-a6,-(sp); jsr int2; movem.l (sp)+,d0-d7/a0-a6; rte
        const uint16_t wrap[] = {0x48E7, 0xFFFE, 0x4EB9, uint16_t(sp[2] >> 16), uint16_t(sp[2]), 0x4CDF, 0x7FFF, 0x4E73};
        for (size_t i = 0; i < 8; ++i) put16(p + kSubInt2 + 2 * i, wrap[i]);
        put16(p + kSubRte, 0x4E73);
        // Boot: jsr init; move #$2000,sr; loop: jsr main; bra.s loop
        const uint16_t boot[] = {0x4EB9, uint16_t(sp[0] >> 16), uint16_t(sp[0]), 0x46FC, 0x2000,
                                 0x4EB9, uint16_t(sp[1] >> 16), uint16_t(sp[1]), 0x60F8};
        for (size_t i = 0; i < 9; ++i) put16(p + kSubBoot + 2 * i, boot[i]);
        // _WAITVSYNC: clr.b flag.w; wait: tst.b flag.w; beq.s wait; rts
        const uint16_t wv[] = {0x4238, uint16_t(kVsyncFlag), 0x4A38, uint16_t(kVsyncFlag), 0x67FA, 0x4E75};
        for (size_t i = 0; i < 6; ++i) put16(p + kSubWaitVsync + 2 * i, wv[i]);
    }

    // ---------------------------------------------------------------- stand-in BIOS: main side
    // Returns true if the PC was handled (the CPU should not execute an instruction this step).
    bool mainBios(uint32_t pc) {
        if (pc == kMainRte) return false;
        switch (pc) {
            case kMainLicense:
                if (firstTime("364")) event("main: BIOS licence screen call ($364), skipped");
                mainCpu.rts();
                return true;
            case kMainSetVint: {
                uint32_t h = mainCpu.getA(1) & 0xFFFFFF;
                put32(&mainRam[0xFD08], h);
                event("main: V-int handler set to %s", hex(h).c_str());
                mainCpu.rts();
                return true;
            }
            case kMainRestart:
                stop(true, "game returned to the BIOS menu (jmp $28C)");
                return true;
            case kMainBuram: {
                // Main-side backup RAM drives the RAM cartridge: report that there is none.
                uint32_t fn = mainCpu.getD(0) & 0xFFFF;
                if (firstTime("mainburam")) event("main: RAM cartridge check, answered: none");
                mainCpu.setD(0, fn == 0 ? 0 : 0xFFFF);
                mainCpu.setD(1, fn == 0 ? 0 : 0xFFFF);
                mainCpu.setCarry(true);
                mainCpu.rts();
                return true;
            }
            default: break;
        }
        if (pc >= kMainStubs + 8 && pc < kMainStubs + 0x100 && (pc & 3) == 0) {
            int v = int((pc - kMainStubs) / 4);
            // Exception frame: SR, then the PC the exception was taken at (or after).
            uint32_t sp = mainCpu.getSP();
            uint32_t at = uint32_t(mainPeek16(sp + 2)) << 16 | mainPeek16(sp + 4);
            stop(true, std::string(vectorName(v)) + " (vector " + std::to_string(v) + ") near " + hex(at & 0xFFFFFF));
            return true;
        }
        stop(true, "jumped into BIOS ROM at " + hex(pc) + " (no stand-in)");
        return true;
    }

    // ---------------------------------------------------------------- stand-in BIOS: sub side
    bool subBios(uint32_t pc) {
        switch (pc) {
            case kSetJmpTbl: subCpu.rts(); return true;
            case kBuram: buram(); subCpu.rts(); return true;
            case kCdBios: cdbios(); subCpu.rts(); return true;
            case kCdBoot: stop(false, "called _CDBOOT ($5F1C), not emulated"); return true;
            default: break;
        }
        if (pc >= kErrSlots && pc < kLevelSlots && (pc - kErrSlots) % 6 == 0) {
            stop(false, std::string("BIOS error handler ") + errSlotName(pc));
            return true;
        }
        if (pc >= kSubStubs + 8 && pc < kSubStubs + 0x100 && (pc & 3) == 0) {
            int v = int((pc - kSubStubs) / 4);
            uint32_t at = subLong(subCpu.getSP() + 2);  // exception frame: SR, then the PC
            stop(false, std::string(vectorName(v)) + " (vector " + std::to_string(v) + ") near " + hex(at & 0xFFFFFF));
            return true;
        }
        // Our own stub code and the jump slots run as normal 68000 code.
        if ((pc >= kSubInt2 && pc < kSubRte + 2) || (pc >= kSubBoot && pc < kSubBoot + 0x12) ||
            (pc >= kSubWaitVsync && pc < kSubWaitVsync + 0x0C) || (pc >= kSetJmpTbl && pc < 0x6000))
            return false;
        stop(false, "jumped into BIOS code at " + hex(pc) + " (no stand-in)");
        return true;
    }

    // CD drive position of CD audio now.
    uint32_t cddaPos() const {
        if (!cdda.playing || cdda.paused) return cdda.pos;
        return cdda.pos + uint32_t((subTime - cdda.since) / kSectorCycles);
    }
    void cddaUpdate() {
        if (!cdda.playing || cdda.paused) return;
        uint32_t pos = cddaPos();
        if (pos < cdda.endLba) return;
        if (cdda.fn == 0x13) {  // repeat
            cdda.pos = cdda.startLba;
            cdda.since = subTime;
        } else {
            cdda.playing = false;
            cdda.pos = cdda.endLba;
            event("CD audio: track %d ended", cdda.track);
        }
    }

    std::string fileAt(uint32_t lba) const {
        if (!haveIso) return "?";
        for (const IsoEntry& e : iso.entries)
            if (!e.isDir && lba >= e.lba && lba < e.lba + std::max<uint32_t>(1, (e.size + 2047) / 2048))
                return lba == e.lba ? e.path : e.path + "+" + std::to_string(lba - e.lba);
        return "not a listed file";
    }

    void startRead(uint32_t lba, uint32_t count) {
        bool cont = lba == cdc.lastLba + 1;
        cdc.lba = lba;
        cdc.remaining = count;
        cdc.reading = count != 0;
        cdc.bufValid = false;
        cdc.readyAt = subTime + (cont ? 0 : kSeekCycles) + kSectorCycles;
        ga.edt = ga.dsr = false;
        ++rep.cdReads;
        event("sub: CD read LBA %u, %u sectors (%s)", lba, count, fileAt(lba).c_str());
    }

    bool cdcLoad() {
        if (cdc.bufValid) return true;
        if (!cdc.reading || subTime < cdc.readyAt) return false;
        if (!disc->readDataSector(cdc.lba, cdc.buf)) {
            std::memset(cdc.buf, 0, sizeof cdc.buf);
            if (firstTime("badlba")) event("sub: CD read past the data track (LBA %u)", cdc.lba);
        }
        uint32_t t = cdc.lba + 150;
        cdc.header[0] = bcd(t / 75 / 60);
        cdc.header[1] = bcd(t / 75 % 60);
        cdc.header[2] = bcd(t % 75);
        cdc.header[3] = 1;
        cdc.bufValid = true;
        cdc.hostPos = 0;
        ++rep.sectorsRead;
        return true;
    }

    void cdcTransfer() {
        switch (ga.dd) {
            case 2: case 3:  // host read through $A12008 / $FF8008
                ga.dsr = true;
                cdc.hostPos = 0;
                return;
            case 4: {  // PCM wave RAM (current bank)
                uint32_t dst = (uint32_t(ga.dmaAddr) << 2) & 0xFFF;
                uint8_t* bank = pcm.bankRam();
                for (int i = 0; i < 2048; ++i) bank[(dst + i) & 0xFFF] = cdc.buf[i];
                ga.dmaAddr = uint16_t(ga.dmaAddr + 2048 / 4);
                break;
            }
            case 5: {  // PRG-RAM
                uint32_t dst = uint32_t(ga.dmaAddr) << 3;
                for (int i = 0; i < 2048; ++i) prgRam[(dst + i) & (kPrgRamSize - 1)] = cdc.buf[i];
                ga.dmaAddr = uint16_t(ga.dmaAddr + 2048 / 8);
                break;
            }
            case 7: {  // Word RAM (2M)
                uint32_t dst = uint32_t(ga.dmaAddr) << 3;
                for (int i = 0; i < 2048; ++i) wordRam[(dst + i) & (kWordRamSize - 1)] = cdc.buf[i];
                ga.dmaAddr = uint16_t(ga.dmaAddr + 2048 / 8);
                break;
            }
            default:
                if (firstTime("dd" + std::to_string(ga.dd))) event("sub: CDC destination %d not emulated", ga.dd);
                break;
        }
        ga.dsr = false;
        ga.edt = true;
    }

    void cdbios() {
        int fn = int(subCpu.getD(0) & 0xFFFF);
        ++rep.cdbiosCalls[fn];
        uint32_t a0 = subCpu.getA(0), a1 = subCpu.getA(1);
        bool carry = false;
        switch (fn) {
            case 0x02:  // MSCSTOP
                cdda.playing = cdda.paused = false;
                break;
            case 0x03:  // MSCPAUSEON
                if (cdda.playing && !cdda.paused) { cdda.pos = cddaPos(); cdda.paused = true; }
                break;
            case 0x04:  // MSCPAUSEOFF
                if (cdda.playing && cdda.paused) { cdda.paused = false; cdda.since = subTime; }
                break;
            case 0x08: case 0x09: case 0x10: case 0x15: case 0x16: case 0x19:
            case 0x80: case 0x84: case 0x85: case 0x86: case 0x95:
                break;  // nothing to do for a stand-in drive
            case 0x11: case 0x12: case 0x13: {  // MSCPLAY, MSCPLAY1, MSCPLAYR
                int track = subRead16(a0);
                const auto& tr = disc->tracks();
                if (track >= 1 && track <= int(tr.size()) && tr[track - 1].mode == TrackMode::Audio) {
                    cdda.playing = true;
                    cdda.paused = false;
                    cdda.track = track;
                    cdda.fn = fn;
                    cdda.trackStart = cdda.startLba = tr[track - 1].startLba;
                    const Track& last = fn == 0x11 ? tr.back() : tr[track - 1];
                    cdda.endLba = last.startLba + last.sectorCount;
                    cdda.pos = cdda.startLba;
                    cdda.since = subTime;
                    event("sub: CD audio %s track %d", cdbiosName(fn), track);
                } else {
                    cdda.playing = false;
                    event("sub: CD audio play of track %d, which is not audio", track);
                }
                break;
            }
            case 0x17: startRead(subLong(a0), 0xFFFFFFFF); break;  // ROMREAD
            case 0x18: cdc.lba = subLong(a0); cdc.reading = false; cdc.bufValid = false; break;  // ROMSEEK
            case 0x20: startRead(subLong(a0), subLong(a0 + 4)); break;  // ROMREADN
            case 0x21: {  // ROMREADE
                uint32_t s = subLong(a0), e = subLong(a0 + 4);
                startRead(s, e >= s ? e - s : 0);
                break;
            }
            case 0x81: {  // CDBSTAT
                cddaUpdate();
                uint8_t* st = &prgRam[kCdStat];
                std::memset(st, 0, 0x20);
                put32(st + 8, 0xFFFFFFFF);
                put32(st + 12, 0xFFFFFFFF);
                put16(st, 0x0500);
                if (cdda.playing) {
                    uint32_t pos = cddaPos();
                    put16(st, cdda.paused ? 0x0500 : 0x0100);
                    put32(st + 8, bcdTime(pos + 150));
                    put32(st + 12, bcdTime(pos - cdda.trackStart));
                }
                subCpu.setA(0, kCdStat);
                break;
            }
            case 0x87: case 0x88: cdc.reading = true; break;  // CDCSTART(P)
            case 0x89: cdc.reading = false; cdc.bufValid = false; ga.edt = ga.dsr = false; break;  // CDCSTOP
            case 0x8A: carry = !cdcLoad(); break;  // CDCSTAT
            case 0x8B:  // CDCREAD
                if (!cdcLoad()) { carry = true; break; }
                subCpu.setD(0, uint32_t(cdc.header[0]) << 24 | uint32_t(cdc.header[1]) << 16 |
                                   uint32_t(cdc.header[2]) << 8 | cdc.header[3]);
                cdcTransfer();
                break;
            case 0x8C:  // CDCTRN: sector to a0, header to a1
                if (!cdc.bufValid) { carry = true; break; }
                for (uint32_t i = 0; i < 2048; ++i) subWrite8((a0 + i) & 0xFFFFFF, cdc.buf[i]);
                for (uint32_t i = 0; i < 4; ++i) subWrite8((a1 + i) & 0xFFFFFF, cdc.header[i]);
                subCpu.setA(0, a0 + 2048);
                subCpu.setA(1, a1 + 4);
                ga.edt = true;
                break;
            case 0x8D:  // CDCACK
                if (cdc.bufValid) {
                    cdc.bufValid = false;
                    cdc.lastLba = cdc.lba++;
                    cdc.readyAt = subTime + kSectorCycles;
                    if (cdc.remaining != 0xFFFFFFFF && --cdc.remaining == 0) cdc.reading = false;
                }
                ga.edt = ga.dsr = false;
                break;
            default:
                if (firstTime("cdbios" + std::to_string(fn))) event("sub: _CDBIOS $%02X (%s) not emulated", fn, cdbiosName(fn));
                carry = true;
                break;
        }
        if (fn != 0x8A && fn != 0x81 && fn != 0x8B && fn != 0x8C && fn != 0x8D && fn != 0x20 &&
            firstTime("cdbios" + std::to_string(fn)))
            event("sub: _CDBIOS $%02X (%s)", fn, cdbiosName(fn));
        subCpu.setCarry(carry);
    }

    // Backup RAM (internal, 8 KB), as a list of files. The app saves it with saveBackupRam().
    int bramFree() const {
        int used = 3 + int((bramFiles.size() + 1) / 2);  // header blocks + directory entries
        for (const BramFile& f : bramFiles) used += f.blocks;
        return std::max(0, 128 - used);
    }
    int bramFind(uint32_t nameAddr) {
        uint8_t n[11];
        for (int i = 0; i < 11; ++i) n[i] = subRead8((nameAddr + i) & 0xFFFFFF);
        for (size_t i = 0; i < bramFiles.size(); ++i)
            if (std::memcmp(bramFiles[i].name, n, 11) == 0) return int(i);
        return -1;
    }
    void buram() {
        int fn = int(subCpu.getD(0) & 0xFFFF);
        ++rep.buramCalls[fn];
        uint32_t a0 = subCpu.getA(0), a1 = subCpu.getA(1);
        bool carry = false;
        switch (fn) {
            case 0:  // BRMINIT: formatted, 8 KB
                for (int i = 0; i < 12; ++i) subWrite8((a1 + i) & 0xFFFFFF, uint8_t("SEGA_CD_ROM"[i]));
                subCpu.setD(0, 1);
                break;
            case 1:  // BRMSTAT: free blocks, number of files
                subCpu.setD(0, uint32_t(bramFree()));
                subCpu.setD(1, uint32_t(bramFiles.size()));
                break;
            case 2: case 3: {  // BRMSERCH, BRMREAD
                int i = bramFind(a0);
                if (i < 0) { carry = true; break; }
                const BramFile& f = bramFiles[size_t(i)];
                if (fn == 3)
                    for (size_t k = 0; k < f.data.size(); ++k) subWrite8((a1 + uint32_t(k)) & 0xFFFFFF, f.data[k]);
                subCpu.setD(0, f.blocks);
                subCpu.setD(1, f.flag);
                break;
            }
            case 4: {  // BRMWRITE: a0 = name[11], flag, blocks.w; a1 = data
                BramFile f;
                for (int i = 0; i < 11; ++i) f.name[i] = subRead8((a0 + i) & 0xFFFFFF);
                f.flag = subRead8((a0 + 11) & 0xFFFFFF);
                f.blocks = uint16_t(subRead8((a0 + 12) & 0xFFFFFF) << 8 | subRead8((a0 + 13) & 0xFFFFFF));
                f.data.resize(size_t(f.blocks) * (f.flag ? 32 : 64));
                for (size_t k = 0; k < f.data.size(); ++k) f.data[k] = subRead8((a1 + uint32_t(k)) & 0xFFFFFF);
                int old = bramFind(a0);
                if (old >= 0) bramFiles.erase(bramFiles.begin() + old);
                if (bramFree() < f.blocks + 1) { carry = true; break; }
                bramFiles.push_back(std::move(f));
                ++bramChanges;
                event("sub: backup RAM save written");
                break;
            }
            case 5: {  // BRMDEL
                int i = bramFind(a0);
                if (i < 0) carry = true;
                else { bramFiles.erase(bramFiles.begin() + i); ++bramChanges; }
                break;
            }
            case 6: bramFiles.clear(); ++bramChanges; break;  // BRMFORMAT
            case 8: {  // BRMVERIFY
                int i = bramFind(a0);
                if (i < 0) { carry = true; break; }
                const BramFile& f = bramFiles[size_t(i)];
                for (size_t k = 0; k < f.data.size() && !carry; ++k)
                    carry = subRead8((a1 + uint32_t(k)) & 0xFFFFFF) != f.data[k];
                break;
            }
            default:
                if (firstTime("buram" + std::to_string(fn))) event("sub: _BURAM function %d not emulated", fn);
                carry = true;
                break;
        }
        if (firstTime("buramcall" + std::to_string(fn))) event("sub: _BURAM function %d", fn);
        subCpu.setCarry(carry);
    }

    // ---------------------------------------------------------------- running
    void resetMachine() {
        ga = GateArray{};
        subPending = 0;
        timerPeriod = timerNext = 0;
        cdc = Cdc{};
        cdda = Cdda{};
        bramFiles.clear();
        z80BusReq = false;
        std::memset(ioData, 0, sizeof ioData);
        std::memset(ioCtrl, 0, sizeof ioCtrl);
        pcm.reset();
        pcmTime = 0;
        mainTime = subTime = lineStartMain = 0;
        fm.reset();
        fmOut.clear();
        pcmOut.clear();
        audioOut.clear();
        audioFrac = 0;
        std::memset(pcmLp, 0, sizeof pcmLp);
        cddaBufCount = 0;
        vintAt = 0;
        vintArmed = mainYield = lastDisplay = false;
        frame = 0;
        ringPos[0] = ringPos[1] = 0;
        seen[0].clear();
        seen[1].clear();
        onceEvents.clear();
        rep.main = CpuReport{};
        rep.sub = CpuReport{};
        rep.main.name = "main";
        rep.sub.name = "sub";
        rep.main.startPc = 0xFF0000;
        rep.sub.startPc = kSubBoot;
        mainCpu.boot(0xFF0000, kMainSsp);
        subCpu.boot(kSubBoot, kSubSsp);
        updateMainIpl();
        updateSubIpl();
    }

    void stepMain() {
        uint32_t pc = mainCpu.getPC() & 0xFFFFFF;
        if (pc < 0x020000 && mainBios(pc)) return;
        ring[0][ringPos[0]++ & 15] = pc;
        auto c0 = mainCpu.getClock();
        mainCpu.execute();
        mainTime += uint64_t(std::max<int64_t>(mainCpu.getClock() - c0, 4));
        ++rep.main.instructions;
        if (mainCpu.isHalted()) stop(true, "CPU halted (double fault)");
    }
    void stepSub() {
        uint32_t pc = subCpu.getPC() & 0xFFFFFF;
        if (pc < kSpLoad && subBios(pc)) return;
        ring[1][ringPos[1]++ & 15] = pc;
        auto c0 = subCpu.getClock();
        subCpu.execute();
        subTime += uint64_t(std::max<int64_t>(subCpu.getClock() - c0, 4));
        ++rep.sub.instructions;
        if (subCpu.isHalted()) stop(false, "CPU halted (double fault)");
    }

    void runMainUntil(uint64_t t) {
        while (mainTime < t) {
            if (vintArmed && mainTime >= vintAt) {
                vintArmed = false;
                vdp.raiseVint();
                updateMainIpl();
            }
            if (rep.main.stopped) { mainTime = t; break; }
            stepMain();
            if (mainYield) { mainYield = false; break; }
        }
    }
    void subTimers(uint64_t upTo) {
        while (timerPeriod && timerNext <= upTo) {
            subPending |= 0x08;
            timerNext += timerPeriod;
            updateSubIpl();
        }
    }
    void runSubUntil(uint64_t t) {
        bool held = !(ga.resetReg & 1) || (ga.resetReg & 2);
        if (rep.sub.stopped || held) {
            subTimers(t);
            subTime = std::max(subTime, t);
            return;
        }
        while (subTime < t && !rep.sub.stopped) {
            subTimers(subTime);
            stepSub();
        }
    }

    // The light gun sees the beam on its line: with port 2's /HL enabled, that raises the
    // external interrupt (if enabled) and latches the HV counter. Games that never switch the
    // latch on (register 0 bit 1) still get the value for that line, as on other emulators.
    void gunLine() {
        if (!gun.connected) return;
        uint8_t out = uint8_t(ioData[1] & ioCtrl[1]);
        if (gun.onScreen && line == gun.y && line < Vdp::kActiveLines && Justifier::blueSelected(out) &&
            (ioCtrl[1] & 0x80)) {
            if (vdp.reg(11) & 0x08) vdp.raiseExternal();
            vdp.setHvLatch(((vdp.reg(0) & 0x02) ? 0x10000u : 0x20000u) | gun.hvAt());
        } else if (vdp.hvLatch() & 0x20000) {
            vdp.setHvLatch(0);
        }
    }

    void runFrame() {
        uint64_t lineStartSub = subTime;
        video = VideoFrame{};
        for (int r = 0; r < 24; ++r) video.regs[r] = vdp.reg(r);
        for (uint32_t& w : vdp.activeWrites) w = 0;
        for (line = 0; line < Vdp::kLines; ++line) {
            vdp.startLine(line);
            gunLine();
            if (line < Vdp::kActiveLines) {
                vdp.renderLine(line, &fb[size_t(line) * SegaCd::kScreenWidth]);
                if (line == 0) fbWidth = vdp.lineWidth();
            }
            if (line == Vdp::kActiveLines) {
                prgRam[kVsyncFlag] = 0xFF;  // releases _WAITVSYNC
                vintAt = lineStartMain + kVintDelay;
                vintArmed = true;
            }
            updateMainIpl();
            uint64_t mainEnd = lineStartMain + kMainPerLine;
            uint64_t subEnd = lineStartSub + kSubPerLine;
            while (mainTime < mainEnd || subTime < subEnd) {
                runMainUntil(std::min(mainEnd, mainTime + kInterleave));
                uint64_t done = std::min(mainTime, mainEnd) - std::min(lineStartMain, mainTime);
                uint64_t subTarget = mainTime >= mainEnd ? subEnd : lineStartSub + done * kSubPerLine / kMainPerLine;
                runSubUntil(std::min(subTarget, subEnd));
                if (rep.main.stopped && rep.sub.stopped) { mainTime = mainEnd; subTime = subEnd; }
            }
            lineStartMain += kMainPerLine;
            lineStartSub += kSubPerLine;
        }
        if (vdp.displayEnabled() != lastDisplay) {
            lastDisplay = vdp.displayEnabled();
            event("display turned %s", lastDisplay ? "on" : "off");
        }
        pcmSync();
        mixAudio(lineStartSub - Vdp::kLines * kSubPerLine, lineStartSub);
        for (int i = 0; i < 3; ++i) video.activeWrites[i] = vdp.activeWrites[i];
        lastVideo = video;
        ++frame;
    }

    // ---------------------------------------------------------------- sound
    // Reads one CD audio sample (stereo frame) at an absolute disc sample index (LBA * 588 + n).
    bool cddaSample(uint64_t index, int16_t& l, int16_t& r) {
        uint32_t lba = uint32_t(index / 588);
        if (lba < cddaBufLba || lba >= cddaBufLba + cddaBufCount) {
            cddaBufCount = 0;
            const Track* t = nullptr;
            for (const Track& tr : disc->tracks())
                if (lba >= tr.startLba && lba < tr.startLba + tr.sectorCount) t = &tr;
            if (!t || t->mode != TrackMode::Audio) return false;
            uint32_t n = std::min<uint32_t>(16, t->startLba + t->sectorCount - lba);
            cddaBuf.resize(size_t(n) * 2352);
            if (!disc->readAudio(t->number, lba - t->startLba, cddaBuf.data(), n)) return false;
            cddaBufLba = lba;
            cddaBufCount = n;
        }
        const uint8_t* p = &cddaBuf[size_t(lba - cddaBufLba) * 2352 + size_t(index % 588) * 4];
        l = int16_t(p[0] | p[1] << 8);  // little-endian, left first
        r = int16_t(p[2] | p[3] << 8);
        return true;
    }

    // Mixes the sound of the frame that ran from sub time t0 to t1 into audioOut.
    void mixAudio(uint64_t t0, uint64_t t1) {
        uint64_t total = (t1 - t0) * SegaCd::kAudioRate + audioFrac;
        size_t n = size_t(total / kSubClock);
        audioFrac = total % kSubClock;
        audioOut.assign(n * 2, 0);
        std::vector<int32_t> mix(n * 2, 0);

        // The console smooths the PCM chip's stepped output with an analog filter before mixing.
        // Approximated by two one-pole low-passes at 12 kHz (about -3 dB at 7.7 kHz overall).
        {
            constexpr float kA = 0.9014f;  // 1 - exp(-2 pi 12000 / 32552)
            for (size_t i = 0; i + 1 < pcmOut.size(); i += 2)
                for (int c = 0; c < 2; ++c) {
                    float x = pcmOut[i + size_t(c)];
                    pcmLp[0][c] += kA * (x - pcmLp[0][c]);
                    pcmLp[1][c] += kA * (pcmLp[0][c] - pcmLp[1][c]);
                    pcmOut[i + size_t(c)] = int16_t(std::clamp(int(pcmLp[1][c]), -32768, 32767));
                }
        }
        // FM and PCM: stretch this frame's chip samples over the output samples.
        fm.run(lineStartMain, fmOut);
        for (std::vector<int16_t>* src : {&fmOut, &pcmOut}) {
            size_t sn = src->size() / 2;
            for (size_t i = 0; sn && i < n; ++i) {
                // Linear interpolation between neighbouring chip samples.
                uint64_t pos = uint64_t(i) * sn * 256 / n;
                size_t k = size_t(pos >> 8), k1 = std::min(sn - 1, k + 1);
                int f = int(pos & 255);
                for (int c = 0; c < 2; ++c)
                    mix[2 * i + c] += ((*src)[2 * k + c] * (256 - f) + (*src)[2 * k1 + c] * f) >> 8;
            }
            src->clear();
        }

        // CD audio plays at 44.1 kHz from where the drive is.
        if (cdda.playing && !cdda.paused) {
            uint64_t start = uint64_t(cdda.pos) * 588 + (t0 > cdda.since ? (t0 - cdda.since) * 588 / kSectorCycles : 0);
            uint64_t end = uint64_t(cdda.endLba) * 588;
            for (size_t i = 0; i < n; ++i) {
                uint64_t idx = start + i;
                if (idx >= end) {
                    if (cdda.fn != 0x13) break;  // MSCPLAYR repeats the track
                    idx = uint64_t(cdda.startLba) * 588 + (idx - end) % ((end - uint64_t(cdda.startLba) * 588) | 1);
                }
                int16_t l, r;
                if (!cddaSample(idx, l, r)) break;
                mix[2 * i] += l;
                mix[2 * i + 1] += r;
            }
        }
        for (size_t i = 0; i < n * 2; ++i) audioOut[i] = int16_t(std::clamp(mix[i], -32768, 32767));
    }

    // ---------------------------------------------------------------- save states
    // Everything that changes while the game runs. Not included: the disc, reports, backup RAM
    // and host input (pad, gun), which the app sets every frame.
    void state(StateIo& s) {
        uint32_t id[6] = {rep.ipLoadSize, rep.spLoadSize, rep.spEntries[0], rep.spEntries[1], rep.spEntries[2],
                          rep.spEntries[3]};
        uint32_t check[6];
        std::memcpy(check, id, sizeof id);
        s.pod(check);
        if (std::memcmp(check, id, sizeof id) != 0) { s.fail(); return; }  // another disc
        mainCpu.state(s);
        subCpu.state(s);
        s.vec(mainRom); s.vec(mainRam); s.vec(prgRam); s.vec(wordRam); s.vec(z80Ram); s.vec(backupRam);
        pcm.state(s);
        s.pod(pcmTime); s.pod(audioFrac); s.pod(pcmLp);
        s.vec(cddaBuf, true); s.pod(cddaBufLba); s.pod(cddaBufCount);
        vdp.state(s);
        s.pod(ga); s.pod(subPending); s.pod(timerPeriod); s.pod(timerNext); s.pod(cdc); s.pod(cdda);
        // Backup RAM (in-game saves) is left out on purpose: loading an older state must not
        // undo saves made since, and the app keeps backup RAM in its own file.
        s.pod(z80BusReq); s.pod(ioData); s.pod(ioCtrl);
        s.vec(fb); s.pod(fbWidth); s.pod(psgWrites);
        std::vector<uint8_t> fmState;
        if (s.saving()) fm.saveState(fmState);
        s.vec(fmState, true);
        if (!s.saving() && s.ok() && !fm.loadState(fmState)) s.fail();
        s.pod(mainTime); s.pod(subTime); s.pod(lineStartMain); s.pod(vintAt); s.pod(vintArmed);
        s.pod(mainYield); s.pod(frame); s.pod(line); s.pod(lastDisplay);
        s.pod(rep.main.stopped); s.pod(rep.sub.stopped);
    }

    void finishCpu(bool isMain) {
        CpuReport& c = isMain ? rep.main : rep.sub;
        Cpu& cpu = isMain ? mainCpu : subCpu;
        c.pc = cpu.getPC() & 0xFFFFFF;
        if (!c.stopped) {
            if (!isMain && c.pc >= kSubWaitVsync && c.pc < kSubWaitVsync + 0x0C) c.state = "waiting for V-blank (_WAITVSYNC)";
            else c.state = "running";
        }
        int k = isMain ? 0 : 1;
        size_t n = std::min<size_t>(ringPos[k], 12);
        c.trace.clear();
        for (size_t i = ringPos[k] - n; i < ringPos[k]; ++i) {
            uint32_t pc = ring[k][i & 15];
            char dasm[128] = {};
            cpu.disassemble(dasm, pc);
            for (char& ch : dasm) if (ch == '\t') ch = ' ';
            c.trace.push_back(hex(pc).substr(1) + "  " + dasm);
        }
    }
};

SegaCd::SegaCd() : impl_(new Impl()) {}
SegaCd::~SegaCd() = default;

uint8_t SegaCd::mainRead8(uint32_t a) {
    uint16_t w = impl_->mainPeek16(a & 0xFFFFFE);
    if (a >= 0xA12000 && a < 0xA12040) return impl_->mainGaRead8(a & 0x3F);
    return (a & 1) ? uint8_t(w) : uint8_t(w >> 8);
}
uint8_t SegaCd::subRead8(uint32_t a) {
    uint16_t w = impl_->subPeek16(a & 0xFFFFFE);
    if (a >= 0xFF8000) return impl_->subGaRead8(a & 0x1FF);
    return (a & 1) ? uint8_t(w) : uint8_t(w >> 8);
}

bool SegaCd::loadBootPrograms(const Disc& disc, std::string& err) {
    Impl& m = *impl_;
    uint8_t hdr[512];
    SegaCdHeader h;
    if (!disc.readData(0, hdr, sizeof hdr) || !parseSegaCdHeader(hdr, h, err)) {
        if (err.empty()) err = "cannot read the system area";
        return false;
    }
    // The IP runs from disc offset 0x200 to the end of the area the header gives.
    uint32_t ipEnd = h.ipOffset + h.ipSize;
    if (ipEnd <= kIpDiscStart || ipEnd - kIpDiscStart > 0xFD00) { err = "IP size out of range"; return false; }
    if (h.spSize < 0x30 || kSpLoad + h.spSize > kPrgRamSize) { err = "SP size out of range"; return false; }
    m.disc = &disc;
    m.rep = RunReport{};
    m.rep.ipLoadSize = ipEnd - kIpDiscStart;
    m.rep.spLoadSize = h.spSize;
    if (!disc.readData(kIpDiscStart, m.mainRam.data(), m.rep.ipLoadSize)) { err = "cannot read the IP"; return false; }
    if (!disc.readData(h.spOffset, m.prgRam.data() + kSpLoad, h.spSize)) { err = "cannot read the SP"; return false; }
    // SP entry table: four word offsets at $6020, each relative to $6020.
    for (int i = 0; i < 4; ++i) {
        uint32_t at = 0x6020 + 2 * i;
        m.rep.spEntries[i] = 0x6020 + get16(&m.prgRam[at]);
    }
    std::string isoErr;
    m.haveIso = readIsoVolume([&](uint32_t lba, uint8_t* out) { return disc.readDataSector(lba, out); }, m.iso, isoErr);

    m.buildBios(m.rep.spEntries);
    m.vdp.reset();
    m.resetMachine();
    return true;
}

void SegaCd::setPad(uint8_t buttons) { impl_->pad = buttons; }
void SegaCd::setGun(bool connected, int x, int y, bool onScreen, bool trigger, bool start) {
    Justifier& g = impl_->gun;
    g.connected = connected;
    g.x = std::clamp(x, 0, kScreenWidth - 1);
    g.y = std::clamp(y, 0, kScreenHeight - 1);
    g.onScreen = connected && onScreen;
    g.trigger = connected && trigger;
    g.start = connected && start;
}

// Backup RAM file: "SNRBRAM1", file count (u16), then per file: name (11 bytes), flag (u8),
// blocks (u16), data length (u32), data. Big-endian.
static constexpr char kBramMagic[8] = {'S', 'N', 'R', 'B', 'R', 'A', 'M', '1'};
std::vector<uint8_t> SegaCd::saveBackupRam() const {
    std::vector<uint8_t> out(kBramMagic, kBramMagic + 8);
    auto put = [&](uint32_t v, int bytes) { for (int i = bytes - 1; i >= 0; --i) out.push_back(uint8_t(v >> (8 * i))); };
    put(uint32_t(impl_->bramFiles.size()), 2);
    for (const auto& f : impl_->bramFiles) {
        out.insert(out.end(), f.name, f.name + 11);
        put(f.flag, 1);
        put(f.blocks, 2);
        put(uint32_t(f.data.size()), 4);
        out.insert(out.end(), f.data.begin(), f.data.end());
    }
    return out;
}
bool SegaCd::loadBackupRam(const std::vector<uint8_t>& in) {
    size_t at = 0;
    auto get = [&](int bytes, uint32_t& v) {
        if (in.size() - at < size_t(bytes)) return false;
        v = 0;
        for (int i = 0; i < bytes; ++i) v = v << 8 | in[at++];
        return true;
    };
    if (in.size() < 10 || std::memcmp(in.data(), kBramMagic, 8) != 0) return false;
    at = 8;
    uint32_t count = 0;
    if (!get(2, count) || count > 128) return false;
    std::vector<Impl::BramFile> files;
    for (uint32_t i = 0; i < count; ++i) {
        Impl::BramFile f;
        if (in.size() - at < 11) return false;
        std::memcpy(f.name, &in[at], 11);
        at += 11;
        uint32_t flag = 0, blocks = 0, len = 0;
        if (!get(1, flag) || !get(2, blocks) || !get(4, len)) return false;
        if (len != blocks * (flag ? 32u : 64u) || in.size() - at < len) return false;
        f.flag = uint8_t(flag);
        f.blocks = uint16_t(blocks);
        f.data.assign(in.begin() + long(at), in.begin() + long(at + len));
        at += len;
        files.push_back(std::move(f));
    }
    if (at != in.size()) return false;
    uint32_t used = 3 + (count + 1) / 2;  // as in bramFree()
    for (const auto& f : files) used += f.blocks;
    if (used > 128) return false;
    impl_->bramFiles = std::move(files);
    return true;
}
uint32_t SegaCd::backupRamChanges() const { return impl_->bramChanges; }

// Save state file: "SNRSTAT1", payload size (u32), FNV-1a hash of the payload (u64), payload.
// Host byte order: states are for the same phone and app version line.
static constexpr char kStateMagic[8] = {'S', 'N', 'R', 'S', 'T', 'A', 'T', '1'};
static uint64_t fnv1a(const uint8_t* p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
std::vector<uint8_t> SegaCd::saveState() {
    std::vector<uint8_t> payload;
    StateIo s(payload);
    impl_->state(s);
    std::vector<uint8_t> out(kStateMagic, kStateMagic + 8);
    uint32_t n = uint32_t(payload.size());
    uint64_t h = fnv1a(payload.data(), payload.size());
    out.insert(out.end(), reinterpret_cast<uint8_t*>(&n), reinterpret_cast<uint8_t*>(&n) + 4);
    out.insert(out.end(), reinterpret_cast<uint8_t*>(&h), reinterpret_cast<uint8_t*>(&h) + 8);
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}
bool SegaCd::loadState(const std::vector<uint8_t>& in) {
    Impl& m = *impl_;
    if (!m.disc || in.size() < 20 || std::memcmp(in.data(), kStateMagic, 8) != 0) return false;
    uint32_t n = 0;
    uint64_t h = 0;
    std::memcpy(&n, &in[8], 4);
    std::memcpy(&h, &in[12], 8);
    if (in.size() - 20 != n || fnv1a(&in[20], n) != h) return false;
    std::vector<uint8_t> undo = saveState();  // put back if the snapshot does not fit
    StateIo s(&in[20], n);
    m.state(s);
    if (!s.ok() || !s.atEnd()) {
        StateIo u(&undo[20], undo.size() - 20);
        m.state(u);
        return false;
    }
    m.pcmOut.clear();
    m.audioOut.clear();
    m.fmOut.clear();
    m.event("save state loaded");
    return true;
}
const uint32_t* SegaCd::framebuffer() const { return impl_->fb.data(); }
int SegaCd::frameWidth() const { return impl_->fbWidth; }
bool SegaCd::running() const { return impl_->disc && !(impl_->rep.main.stopped && impl_->rep.sub.stopped); }
bool SegaCd::gunInUse() const {
    const Impl& m = *impl_;
    return m.gun.connected && (m.ioCtrl[1] & 0x80) && (m.vdp.reg(11) & 0x08);
}
void SegaCd::runFrame() {
    Impl& m = *impl_;
    if (running()) {
        m.menuFinder.frame(m.pad);
        m.runFrame();
        if (gunInUse() != m.gunWasInUse) {
            m.gunWasInUse = !m.gunWasInUse;
            m.event("light gun %s (port 2 /HL and external interrupt %s)", m.gunWasInUse ? "in use" : "not in use",
                    m.gunWasInUse ? "on" : "off");
        }
    }
    else impl_->audioOut.clear();
}
const int16_t* SegaCd::audio(size_t& frames) const {
    frames = impl_->audioOut.size() / 2;
    return impl_->audioOut.data();
}

RunReport SegaCd::run(uint32_t frames) {
    for (uint32_t f = 0; f < frames && running(); ++f) impl_->runFrame();
    return report();
}

RunReport SegaCd::report() {
    Impl& m = *impl_;
    if (!m.disc) return m.rep;
    m.cddaUpdate();
    RunReport r = m.rep;
    r.frames = m.frame;
    m.finishCpu(true);
    m.finishCpu(false);
    r.main = m.rep.main;
    r.sub = m.rep.sub;
    r.vdpWrites = m.vdp.portWrites();
    r.vdpDmas = m.vdp.dmaCount();
    r.displayOn = m.vdp.displayEnabled();
    if (m.cdda.playing)
        r.cdAudio = std::string(m.cdda.paused ? "paused" : "playing") + ", track " + std::to_string(m.cdda.track);
    else
        r.cdAudio = "stopped";
    char b[160];
    std::snprintf(b, sizeof b, "PCM: %s, channels on %02X", m.pcm.enabled() ? "sounding" : "off", m.pcm.channelsOn());
    r.pcm = b;
    for (int i = 0; i < 8; ++i)
        if (m.pcm.channelsOn() & (1 << i)) r.pcm += "\n    " + m.pcm.describe(i);
    r.polls = "Main CPU reads lately (most often first):\n" + m.pollSummary(true) +
              "Sub CPU reads lately (most often first):\n" + m.pollSummary(false);
    std::snprintf(b, sizeof b, "CD drive: %s, LBA %u; Word RAM %s, RET %d DMNA %d; comm flags main %02X sub %02X",
                  m.cdc.reading ? "reading" : "idle", m.cdc.lba, m.ga.mode1m ? "1M" : "2M", m.ga.ret ? 1 : 0,
                  m.ga.dmna ? 1 : 0, m.ga.mainFlag, m.ga.subFlag);
    r.drive = b;
    const auto& v = m.lastVideo;
    std::string vs = "Video, last frame: H-ints taken " + std::to_string(v.hints) + ", H-int vector " +
                     hex(0xFF0000u | m.ga.hintVector) + "\n    registers at the top:";
    for (int i = 0; i < 24; ++i) {
        std::snprintf(b, sizeof b, "%s%02X", i % 12 == 0 ? "\n     " : " ", v.regs[i]);
        vs += b;
    }
    std::snprintf(b, sizeof b, "\n    writes while drawing: VRAM %u, CRAM %u, VSRAM %u", v.activeWrites[0],
                  v.activeWrites[1], v.activeWrites[2]);
    vs += b;
    if (!v.changes.empty()) {
        vs += "\n    register changes while drawing:";
        for (size_t i = 0; i < v.changes.size(); ++i) vs += (i % 4 == 0 ? "\n     " : ", ") + v.changes[i];
    }
    r.video = vs;
    r.menuFinder = m.menuFinder.describe();
    return r;
}

std::string describeRun(const RunReport& r) {
    char b[200];
    std::string s;
    std::snprintf(b, sizeof b, "Run: %u frames (%.1f s of game time)\n", r.frames, r.frames / 60.0);
    s += b;
    s += "  IP " + std::to_string(r.ipLoadSize) + " bytes, SP " + std::to_string(r.spLoadSize) + " bytes\n";
    s += "  SP entries:";
    for (uint32_t e : r.spEntries) s += " " + hex(e);
    s += "\n";
    for (const CpuReport* c : {&r.main, &r.sub}) {
        std::snprintf(b, sizeof b, "  %s CPU: %s\n    at %s, %llu instructions\n", c->name.c_str(), c->state.c_str(),
                      hex(c->pc).c_str(), static_cast<unsigned long long>(c->instructions));
        s += b;
    }
    std::snprintf(b, sizeof b, "  display %s, %llu VDP writes, %llu DMAs\n", r.displayOn ? "on" : "off",
                  static_cast<unsigned long long>(r.vdpWrites), static_cast<unsigned long long>(r.vdpDmas));
    s += b;
    std::snprintf(b, sizeof b, "  CD: %u reads, %u sectors; CD audio %s\n", r.cdReads, r.sectorsRead, r.cdAudio.c_str());
    s += b;
    if (!r.cdbiosCalls.empty()) {
        s += "  _CDBIOS calls:";
        int n = 0;
        for (auto& [fn, count] : r.cdbiosCalls) {
            std::snprintf(b, sizeof b, "%s %02X x%llu", (n++ % 4 == 0) ? "\n   " : ",", fn, static_cast<unsigned long long>(count));
            s += b;
        }
        s += "\n";
    }
    if (!r.buramCalls.empty()) {
        s += "  _BURAM calls:";
        for (auto& [fn, count] : r.buramCalls) {
            std::snprintf(b, sizeof b, " %d x%llu", fn, static_cast<unsigned long long>(count));
            s += b;
        }
        s += "\n";
    }
    if (!r.pcm.empty()) s += "  " + r.pcm + "\n";
    if (!r.drive.empty()) s += "  " + r.drive + "\n";
    if (!r.video.empty()) s += "  " + r.video + "\n";
    if (!r.menuFinder.empty()) s += "\n" + r.menuFinder;
    if (!r.polls.empty()) s += "\n" + r.polls;
    s += "\nEvents\n";
    for (size_t i = 0; i < r.events.size(); ++i) {
        if (r.eventsDropped && i == kEventsFirst) {
            std::snprintf(b, sizeof b, "  ... %u more ...\n", r.eventsDropped);
            s += b;
        }
        s += "  " + r.events[i] + "\n";
    }
    for (const CpuReport* c : {&r.main, &r.sub}) {
        if (!c->unmapped.empty()) {
            s += "\nUnemulated " + c->name + " accesses\n";
            for (const std::string& u : c->unmapped) s += "  " + u + "\n";
        }
        s += "\nLast " + c->name + " instructions\n";
        for (const std::string& t : c->trace) s += "  " + t + "\n";
    }
    return s;
}

}  // namespace snr
