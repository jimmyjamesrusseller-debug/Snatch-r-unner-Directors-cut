// Finds the RAM byte that tracks a menu's highlighted item, so taps on menu items can later be
// turned into the right D-pad presses. It watches the machine's RAM (main RAM, PRG-RAM, Word
// RAM) around single D-pad presses and keeps two scores per byte:
// - "direction": +2 when the byte moves (by up to 64) the pressed way within 12 frames, -1 when
//   it stays put or moves the other way (a wrap at the end of a menu costs only that point);
// - "change": +1 when it changes after a press, -1 when it does not.
// Both lose 3 when the byte changes while nothing is pressed for half a second (timers,
// animation, graphics). After a few minutes of menu use the best scores are the cursor bytes.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace snr {

class MenuFinder {
public:
    struct Region {
        const char* name;  // for the report, e.g. "main"
        uint32_t base;     // address of the first byte as that CPU sees it
        const uint8_t* data;
        size_t size;
    };
    struct Candidate {
        std::string where;
        int score;
        uint8_t value;
    };

    void setRegions(std::vector<Region> regions) {
        regions_ = std::move(regions);
        total_ = 0;
        for (const Region& r : regions_) total_ += r.size;
        for (auto* v : {&scoreV_, &scoreH_, &scoreC_}) v->assign(total_, 0);
        before_.assign(total_, 0);
        idleSnap_.assign(total_, 0);
    }

    // Once per frame, before the frame runs, with the pad bits (SegaCd::kPad*).
    void frame(uint8_t pad) {
        if (!total_) return;
        uint8_t dpad = pad & 0x0F;
        uint8_t pressed = uint8_t(dpad & ~lastPad_);
        lastPad_ = pad;
        if (pending_ && (++wait_ >= kSettle || pressed)) {
            score();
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
            snapshot(before_);
        }
        if (pad == 0 && !pending_) {
            if (idle_ == 0) snapshot(idleSnap_);
            if (++idle_ > kIdle) {
                size_t i = 0;
                for (const Region& r : regions_)
                    for (size_t k = 0; k < r.size; ++k, ++i)
                        if (r.data[k] != idleSnap_[i]) {
                            add(scoreV_[i], -3);
                            add(scoreH_[i], -3);
                            add(scoreC_[i], -3);
                        }
                idle_ = 0;
            }
        } else {
            idle_ = 0;
        }
    }

    int moves(bool vertical) const { return vertical ? movesV_ : movesH_; }

    // kind: 0 = up/down direction, 1 = left/right direction, 2 = changes on any press.
    std::vector<Candidate> best(int kind, size_t n) const {
        const std::vector<int16_t>& s = kind == 0 ? scoreV_ : kind == 1 ? scoreH_ : scoreC_;
        std::vector<std::pair<int, size_t>> top;
        for (size_t i = 0; i < total_; ++i) {
            if (s[i] <= 0) continue;
            if (top.size() < n || s[i] > top.back().first) {
                top.insert(std::upper_bound(top.begin(), top.end(), std::make_pair(int(s[i]), i),
                                            [](auto& a, auto& b) { return a.first > b.first; }),
                           {int(s[i]), i});
                if (top.size() > n) top.pop_back();
            }
        }
        std::vector<Candidate> out;
        for (auto& [score, i] : top) {
            size_t k = i;
            for (const Region& r : regions_) {
                if (k < r.size) {
                    char b[32];
                    std::snprintf(b, sizeof b, "%s $%06X", r.name, unsigned(r.base + k));
                    out.push_back({b, score, r.data[k]});
                    break;
                }
                k -= r.size;
            }
        }
        return out;
    }

    std::string describe(size_t top = 5) const {
        std::string s = "Menu finder (move through menus with the D-pad to fill this in)\n";
        const char* names[3] = {"up/down", "left/right", "any press"};
        for (int kind = 0; kind < 3; ++kind) {
            char b[64];
            if (kind < 2) std::snprintf(b, sizeof b, "  %s, %d moves:", names[kind], moves(kind == 0));
            else std::snprintf(b, sizeof b, "  %s:", names[kind]);
            s += b;
            auto list = best(kind, top);
            if (list.empty()) s += " none yet";
            for (const Candidate& c : list) {
                std::snprintf(b, sizeof b, "\n    %s=%02X (+%d)", c.where.c_str(), unsigned(c.value), c.score);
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

    void snapshot(std::vector<uint8_t>& to) const {
        size_t i = 0;
        for (const Region& r : regions_) {
            std::copy(r.data, r.data + r.size, to.begin() + long(i));
            i += r.size;
        }
    }

    void score() {
        std::vector<int16_t>& s = vertical_ ? scoreV_ : scoreH_;
        (vertical_ ? movesV_ : movesH_)++;
        size_t i = 0;
        for (const Region& r : regions_)
            for (size_t k = 0; k < r.size; ++k, ++i) {
                int d = int8_t(uint8_t(r.data[k] - before_[i]));
                bool good = d != 0 && (d > 0) == (dir_ > 0) && d >= -64 && d <= 64;
                add(s[i], good ? 2 : -1);
                add(scoreC_[i], d != 0 ? 1 : -1);
            }
    }

    std::vector<Region> regions_;
    size_t total_ = 0;
    std::vector<uint8_t> before_, idleSnap_;
    std::vector<int16_t> scoreV_, scoreH_, scoreC_;
    uint8_t lastPad_ = 0;
    bool pending_ = false, vertical_ = true;
    int dir_ = 0, wait_ = 0, idle_ = 0, movesV_ = 0, movesH_ = 0;
};

}  // namespace snr
