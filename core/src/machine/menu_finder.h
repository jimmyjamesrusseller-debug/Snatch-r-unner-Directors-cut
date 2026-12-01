// Finds the RAM byte that tracks a menu's highlighted item, so taps on menu items can later be
// turned into the right D-pad presses. It watches main RAM around single D-pad presses:
// - a byte that moves a little (by 1 to 8) in the pressed direction within 12 frames scores;
// - a byte that stays put, moves the other way or jumps a lot loses a point;
// - a byte that changes while nothing is pressed for half a second (timers, animation) loses 3.
// After a few minutes of normal menu use, the best scores are the cursor (and similar) bytes.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace snr {

class MenuFinder {
public:
    static constexpr size_t kSize = 0x10000;  // main RAM, $FF0000-$FFFFFF

    struct Candidate {
        uint32_t addr;
        int score;
        uint8_t value;
    };

    // Once per frame, before the frame runs: the pad bits (SegaCd::kPad*) and main RAM.
    void frame(uint8_t pad, const uint8_t* ram) {
        uint8_t dpad = pad & 0x0F;
        uint8_t pressed = uint8_t(dpad & ~lastPad_);
        lastPad_ = pad;
        if (pending_ && (++wait_ >= kSettle || pressed)) {
            score(ram);
            pending_ = false;
        }
        int dir = 0;
        if (pressed == 0x01 || pressed == 0x04) dir = -1;  // up, left
        if (pressed == 0x02 || pressed == 0x08) dir = 1;   // down, right
        if (dir && (pad & 0xF0) == 0) {
            pending_ = true;
            wait_ = 0;
            dir_ = dir;
            vertical_ = pressed <= 0x02;
            before_.assign(ram, ram + kSize);
        }
        if (pad == 0 && !pending_) {
            if (idle_ == 0) idleSnap_.assign(ram, ram + kSize);
            if (++idle_ > kIdle) {
                for (size_t i = 0; i < kSize; ++i)
                    if (ram[i] != idleSnap_[i]) { add(scoreV_[i], -3); add(scoreH_[i], -3); }
                idle_ = 0;
            }
        } else {
            idle_ = 0;
        }
        last_ = ram;
    }

    int moves(bool vertical) const { return vertical ? movesV_ : movesH_; }

    std::vector<Candidate> best(bool vertical, size_t n) const {
        const std::vector<int16_t>& s = vertical ? scoreV_ : scoreH_;
        std::vector<Candidate> out;
        for (size_t i = 0; i < kSize; ++i) {
            if (s[i] <= 0) continue;
            Candidate c{uint32_t(0xFF0000 + i), s[i], last_ ? last_[i] : uint8_t(0)};
            size_t at = out.size();
            while (at > 0 && out[at - 1].score < c.score) --at;
            if (at < n) {
                out.insert(out.begin() + long(at), c);
                if (out.size() > n) out.pop_back();
            }
        }
        return out;
    }

    // One report line per direction, e.g. "up/down 23 moves: $FF8A12=02 (+40) ...".
    std::string describe(size_t top = 6) const {
        std::string s = "Menu finder (move through menus with the D-pad to fill this in)\n";
        for (bool v : {true, false}) {
            char b[64];
            std::snprintf(b, sizeof b, "  %s, %d moves:", v ? "up/down" : "left/right", moves(v));
            s += b;
            auto list = best(v, top);
            if (list.empty()) s += " none yet";
            for (const Candidate& c : list) {
                std::snprintf(b, sizeof b, " $%06X=%02X (+%d)", unsigned(c.addr), unsigned(c.value), c.score);
                s += b;
            }
            s += "\n";
        }
        return s;
    }

private:
    static constexpr int kSettle = 12;  // frames after a press before RAM is compared
    static constexpr int kIdle = 30;    // frames with nothing pressed that count as idle

    static void add(int16_t& v, int d) { v = int16_t(std::max(-1000, std::min(1000, v + d))); }

    void score(const uint8_t* ram) {
        std::vector<int16_t>& s = vertical_ ? scoreV_ : scoreH_;
        (vertical_ ? movesV_ : movesH_)++;
        for (size_t i = 0; i < kSize; ++i) {
            int d = int8_t(uint8_t(ram[i] - before_[i]));
            bool good = d != 0 && (d > 0) == (dir_ > 0) && d >= -8 && d <= 8;
            add(s[i], good ? 2 : -1);
        }
    }

    std::vector<uint8_t> before_, idleSnap_;
    std::vector<int16_t> scoreV_ = std::vector<int16_t>(kSize), scoreH_ = std::vector<int16_t>(kSize);
    const uint8_t* last_ = nullptr;
    uint8_t lastPad_ = 0;
    bool pending_ = false, vertical_ = true;
    int dir_ = 0, wait_ = 0, idle_ = 0, movesV_ = 0, movesH_ = 0;
};

}  // namespace snr
