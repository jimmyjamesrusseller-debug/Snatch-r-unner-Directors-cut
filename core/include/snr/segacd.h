// The Sega CD machine: main and sub 68000s, their memory maps, the gate array, the VDP's
// registers and timing, and a stand-in (HLE) BIOS, so the game's own boot code can run without
// a BIOS file. Draws the picture, plays the sound (FM, PCM, CD audio) and reads a 3-button pad.
#pragma once

#include "snr/disc.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace snr {

struct CpuReport {
    std::string name;
    uint32_t startPc = 0;
    uint32_t pc = 0;
    uint64_t instructions = 0;
    bool stopped = false;
    std::string state;                  // running / waiting for V-blank / why it stopped
    std::vector<std::string> trace;     // last instructions, disassembled
    std::vector<std::string> unmapped;  // first unemulated addresses touched (with the PC)
};

struct RunReport {
    uint32_t ipLoadSize = 0;
    uint32_t spLoadSize = 0;
    uint32_t spEntries[4] = {};         // SP init, main, int2, user
    uint32_t frames = 0;
    CpuReport main, sub;
    std::map<int, uint64_t> cdbiosCalls;  // _CDBIOS function -> count
    std::map<int, uint64_t> buramCalls;   // _BURAM function -> count
    uint32_t cdReads = 0;
    uint32_t sectorsRead = 0;
    std::vector<std::string> events;      // notable things in order, with the frame number
    uint32_t eventsDropped = 0;           // events left out between the first ones and the latest
    uint64_t vdpWrites = 0;
    uint64_t vdpDmas = 0;
    bool displayOn = false;
    std::string cdAudio;                  // what the CD audio is doing at the end
    std::string pcm;                      // PCM chip state at the end
    std::string drive;                    // CD drive and Word RAM state at the end
    std::string video;                    // VDP state and mid-frame changes in the last frame
    std::string menuFinder;               // candidate menu cursor bytes in main RAM
    std::string polls;                    // what each CPU has been reading lately
};

class SegaCd {
public:
    SegaCd();
    ~SegaCd();

    // Copies the IP to main RAM ($FF0000) and the SP to sub PRG-RAM ($6000), builds the
    // stand-in BIOS and resets the machine. The disc must outlive this object.
    bool loadBootPrograms(const Disc& disc, std::string& err);

    // Runs the machine for up to this many video frames (60 per second).
    RunReport run(uint32_t frames);

    // Live play: one video frame per call. Pad bits (1 = held): see the kPad constants.
    static constexpr uint8_t kPadUp = 0x01, kPadDown = 0x02, kPadLeft = 0x04, kPadRight = 0x08,
                             kPadB = 0x10, kPadC = 0x20, kPadA = 0x40, kPadStart = 0x80;
    void setPad(uint8_t buttons);
    // Konami Justifier light gun in port 2 (empty while not connected). x, y: the aimed picture
    // pixel (x within frameWidth()). onScreen false = aimed off the screen (a shot there reloads).
    // start: the gun's own Start button.
    void setGun(bool connected, int x, int y, bool onScreen, bool trigger, bool start = false);
    // True while the game is using the gun (port 2 /HL and the external interrupt both on),
    // i.e. in shooting scenes; elsewhere the app turns taps into button presses.
    bool gunInUse() const;
    // The internal backup RAM (saved games), to keep between runs. Load it after
    // loadBootPrograms (which empties it). backupRamChanges() goes up whenever the game writes,
    // deletes or formats, so the app knows when to save.
    std::vector<uint8_t> saveBackupRam() const;
    bool loadBackupRam(const std::vector<uint8_t>& data);
    uint32_t backupRamChanges() const;
    // Save states: a snapshot of the whole machine, for the same disc. loadState returns false
    // (and changes nothing) for a damaged snapshot or one from another disc or app version.
    std::vector<uint8_t> saveState();
    bool loadState(const std::vector<uint8_t>& data);
    void runFrame();
    // The last frame: kScreenWidth x kScreenHeight pixels, 0xAARRGGBB. frameWidth() is 320 or 256
    // (H40 / H32 mode); pixels to the right of it are black.
    static constexpr int kScreenWidth = 320, kScreenHeight = 224;
    const uint32_t* framebuffer() const;
    int frameWidth() const;
    // The last frame's sound: interleaved stereo 16-bit samples at kAudioRate (about 736 per
    // frame). Valid until the next runFrame.
    static constexpr int kAudioRate = 44100;
    const int16_t* audio(size_t& frames) const;
    // False once both CPUs have stopped (the reason is in the report).
    bool running() const;
    RunReport report();

    // Direct memory access for tests and tools (no side effects).
    uint8_t mainRead8(uint32_t addr);
    uint8_t subRead8(uint32_t addr);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

// Text summary of a run, for the app's report screen.
std::string describeRun(const RunReport& r);

}  // namespace snr
