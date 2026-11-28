#include "snr/segacd.h"

#include "cpu.h"
#include "snr/segacd_header.h"

#include <cstdio>
#include <set>

namespace snr {
namespace {

constexpr uint32_t kMainRam = 0xFF0000, kMainRamSize = 0x10000;
constexpr uint32_t kPrgRamSize = 0x80000;   // sub PRG-RAM, 512 KB
constexpr uint32_t kWordRamSize = 0x40000;  // 256 KB (2M mode)
constexpr uint32_t kSpLoad = 0x6000;
constexpr uint32_t kIpDiscStart = 0x200;    // IP is read from this offset of the data track

std::string hex(uint32_t v, int digits = 6) {
    char b[16];
    std::snprintf(b, sizeof b, "$%0*X", digits, v);
    return b;
}

}  // namespace

// Memory shared by both CPUs, plus one bus per CPU.
struct SegaCd::Impl {
    std::vector<uint8_t> mainRam = std::vector<uint8_t>(kMainRamSize);
    std::vector<uint8_t> prgRam = std::vector<uint8_t>(kPrgRamSize);
    std::vector<uint8_t> wordRam = std::vector<uint8_t>(kWordRamSize);
    uint8_t gateArray[0x40] = {};  // communication registers, plain storage for now

    struct CpuBus : Bus {
        Impl* m = nullptr;
        bool isMain = true;
        CpuProbe* probe = nullptr;
        std::set<uint32_t> seen;
        bool fault = false;

        // Returns a pointer into emulated memory, or nullptr for unemulated space.
        uint8_t* map(uint32_t a) {
            if (isMain) {
                if (a >= kMainRam) return &m->mainRam[a - kMainRam];
                if (a >= 0x020000 && a < 0x040000) {  // PRG-RAM window, bank from $A12003 bits 6-7
                    uint32_t bank = (m->gateArray[3] >> 6) & 3;
                    return &m->prgRam[bank * 0x20000 + (a - 0x020000)];
                }
                if (a >= 0x200000 && a < 0x240000) return &m->wordRam[a - 0x200000];
                if (a >= 0xA12000 && a < 0xA12040) return &m->gateArray[a - 0xA12000];
            } else {
                if (a < kPrgRamSize) return &m->prgRam[a];
                if (a >= 0x080000 && a < 0x0C0000) return &m->wordRam[a - 0x080000];
                if (a >= 0xFF8000 && a < 0xFF8040) return &m->gateArray[a - 0xFF8000];
            }
            return nullptr;
        }

        void unmapped(uint32_t a) {
            if (probe && seen.insert(a).second && probe->unmapped.size() < 8) probe->unmapped.push_back(hex(a));
            fault = true;
        }

        uint8_t read8(uint32_t a) override {
            if (uint8_t* p = map(a)) return *p;
            unmapped(a);
            return 0;
        }
        uint16_t read16(uint32_t a) override {
            a &= ~1u;
            uint8_t* p = map(a);
            if (!p) { unmapped(a); return 0; }
            return uint16_t(p[0] << 8 | map(a + 1)[0]);
        }
        void write8(uint32_t a, uint8_t v) override {
            if (uint8_t* p = map(a)) *p = v;
            else unmapped(a);
        }
        void write16(uint32_t a, uint16_t v) override {
            a &= ~1u;
            uint8_t* p = map(a);
            if (!p) { unmapped(a); return; }
            p[0] = uint8_t(v >> 8);
            map(a + 1)[0] = uint8_t(v);
        }
    };

    CpuBus mainBus, subBus;
    Cpu mainCpu{mainBus}, subCpu{subBus};

    Impl() {
        mainBus.m = this; mainBus.isMain = true;
        subBus.m = this; subBus.isMain = false;
    }
};

SegaCd::SegaCd() : impl_(new Impl()) {}
SegaCd::~SegaCd() = default;

uint8_t SegaCd::mainRead8(uint32_t a) { uint8_t* p = impl_->mainBus.map(a & 0xFFFFFF); return p ? *p : 0; }
uint8_t SegaCd::subRead8(uint32_t a) { uint8_t* p = impl_->subBus.map(a & 0xFFFFFF); return p ? *p : 0; }

bool SegaCd::loadBootPrograms(const Disc& disc, std::string& err) {
    uint8_t hdr[512];
    SegaCdHeader h;
    if (!disc.readData(0, hdr, sizeof hdr) || !parseSegaCdHeader(hdr, h, err)) {
        if (err.empty()) err = "cannot read the system area";
        return false;
    }
    // The IP runs from disc offset 0x200 to the end of the area the header gives.
    uint32_t ipEnd = h.ipOffset + h.ipSize;
    if (ipEnd <= kIpDiscStart || ipEnd - kIpDiscStart > kMainRamSize) { err = "IP size out of range"; return false; }
    if (h.spSize == 0 || kSpLoad + h.spSize > kPrgRamSize) { err = "SP size out of range"; return false; }
    loaded_ = BootProbe{};
    loaded_.ipLoadSize = ipEnd - kIpDiscStart;
    loaded_.spLoadSize = h.spSize;
    if (!disc.readData(kIpDiscStart, impl_->mainRam.data(), loaded_.ipLoadSize)) { err = "cannot read the IP"; return false; }
    if (!disc.readData(h.spOffset, impl_->prgRam.data() + kSpLoad, h.spSize)) { err = "cannot read the SP"; return false; }
    // SP entry table: four word offsets at $6020, each relative to $6020.
    for (int i = 0; i < 4; ++i) {
        uint32_t at = 0x6020 + 2 * i;
        uint16_t off = uint16_t(impl_->prgRam[at] << 8 | impl_->prgRam[at + 1]);
        loaded_.spEntryOffsets[i] = off;
        loaded_.spEntries[i] = 0x6020 + off;
    }
    return true;
}

BootProbe SegaCd::probeBoot(uint64_t maxInstructions) {
    BootProbe p = loaded_;
    p.main.name = "main";
    p.sub.name = "sub";
    p.main.startPc = kMainRam;
    p.sub.startPc = p.spEntries[0];  // SP init entry
    // The reset sequence reads the (absent) BIOS vectors; that is not part of the probe.
    impl_->mainCpu.boot(p.main.startPc, 0xFFFD00);
    impl_->subCpu.boot(p.sub.startPc, 0x5E80);
    impl_->mainBus.seen.clear();
    impl_->subBus.seen.clear();
    impl_->mainBus.probe = &p.main;
    impl_->subBus.probe = &p.sub;

    struct Lane { Cpu& cpu; Impl::CpuBus& bus; CpuProbe& probe; bool isMain; };
    Lane lanes[2] = {{impl_->mainCpu, impl_->mainBus, p.main, true}, {impl_->subCpu, impl_->subBus, p.sub, false}};
    for (uint64_t step = 0; step < maxInstructions; ++step) {
        bool anyRunning = false;
        for (auto& l : lanes) {
            if (l.probe.stopped) continue;
            anyRunning = true;
            uint32_t pc = l.cpu.getPC();
            bool inBios = l.isMain ? pc < 0x020000 : pc < kSpLoad;
            if (inBios) { l.probe.stopped = true; l.probe.stopReason = "BIOS call at " + hex(pc); continue; }
            l.bus.fault = false;
            l.cpu.execute();
            ++l.probe.instructions;
            uint32_t next = l.cpu.getPC();
            if (l.isMain ? next < 0x020000 : next < kSpLoad) {
                // A jump into BIOS code; its prefetch from BIOS space is expected, not a fault.
                l.probe.stopped = true;
                l.probe.stopReason = "BIOS call at " + hex(next);
                l.probe.unmapped.clear();
            } else if (l.bus.fault) { l.probe.stopped = true; l.probe.stopReason = "unemulated hardware access"; }
            else if (l.cpu.isHalted()) { l.probe.stopped = true; l.probe.stopReason = "CPU halted"; }
        }
        if (!anyRunning) break;
    }
    for (auto& l : lanes) {
        l.probe.pc = l.cpu.getPC();
        if (!l.probe.stopped) l.probe.stopReason = "still running after the instruction limit";
    }
    impl_->mainBus.probe = impl_->subBus.probe = nullptr;
    return p;
}

std::string describeBootProbe(const BootProbe& p) {
    std::string s = "Boot probe\n";
    s += "  IP loaded: " + std::to_string(p.ipLoadSize) + " bytes at $FF0000\n";
    s += "  SP loaded: " + std::to_string(p.spLoadSize) + " bytes at $006000\n";
    s += "  SP entries:";
    for (int i = 0; i < 4; ++i) s += " " + hex(p.spEntries[i]);
    s += "\n";
    for (const CpuProbe* c : {&p.main, &p.sub}) {
        s += "  " + c->name + " CPU: start " + hex(c->startPc) + ", " + std::to_string(c->instructions) +
             " instructions, now at " + hex(c->pc) + "\n    " + c->stopReason + "\n";
        if (!c->unmapped.empty()) {
            s += "    unemulated:";
            for (auto& a : c->unmapped) s += " " + a;
            s += "\n";
        }
    }
    return s;
}

}  // namespace snr
