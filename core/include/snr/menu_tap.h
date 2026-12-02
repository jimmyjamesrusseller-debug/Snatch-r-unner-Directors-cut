// Tap-to-select for list menus drawn with a highlight bar (a solid band of one colour across most
// of the screen, like the game's command menu). A tap on a row moves the bar there with Up/Down
// presses, watching the picture after each one, then presses A. A tap on the bar presses A at
// once. A tap with no bar on screen, or too far from it, also just presses A (the old behaviour).
// If the bar stops moving or jumps past the tapped row (end of the list, wrap-around), it gives up
// without pressing A, so a stray tap never picks the wrong item.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace snr {

class MenuTap {
public:
    static constexpr uint8_t kUp = 0x01, kDown = 0x02, kA = 0x40;  // SegaCd::kPad bits
    static constexpr int kMaxRows = 10;      // farther than this from the bar: a plain A press
    static constexpr int kHoldFrames = 3;    // how long each button is held
    static constexpr int kWaitFrames = 40;   // how long to wait for the bar to move

    struct Bar { bool found = false; int top = 0, height = 0, left = 0, right = 0; };

    // A tap on picture pixel (x, y). Replaces any tap still in progress.
    void tap(int x, int y) { tapX_ = x; tapY_ = y; state_ = Pending; hold_ = 0; }
    bool busy() const { return state_ != Idle || hold_ > 0 || release_ > 0; }

    // Once per frame, before the machine runs it: the buttons to add to the pad, given the last
    // finished frame (width x height pixels, row stride `stride`, 0xAARRGGBB).
    uint8_t step(const uint32_t* fb, int width, int height, int stride) {
        if (hold_ > 0) { --hold_; return held_; }
        if (release_ > 0) { --release_; return 0; }
        if (state_ == Idle) return 0;
        Bar bar = findBar(fb, width, height, stride, tapY_);
        if (state_ == Pending) {
            if (!bar.found) return press(kA);
            int rows = rowsTo(bar);
            if (rows == 0 || std::abs(rows) > kMaxRows) return press(kA);
            return move(bar, rows);
        }
        // Waiting for the bar to move after an Up/Down press.
        if (bar.found && bar.top != lastTop_) {
            if (bar.top == seenTop_) {
                if (++stable_ < 2) return 0;      // same new place two frames in a row
            } else {
                seenTop_ = bar.top;
                stable_ = 1;
                return 0;
            }
            int rows = rowsTo(bar);
            if (rows == 0) return press(kA);
            if ((rows > 0) != (dir_ > 0)) { state_ = Idle; return 0; }  // jumped past: give up
            return move(bar, rows);
        }
        if (--wait_ <= 0) state_ = Idle;  // the bar did not move: end of the list
        return 0;
    }

    // The highlight bar nearest line `nearY`: the band of lines where one colour (not near-black)
    // runs unbroken across at least half the width, 4 to 24 lines tall.
    static Bar findBar(const uint32_t* fb, int width, int height, int stride, int nearY) {
        Bar best;
        int bestDist = 1 << 30;
        uint32_t bandColor = 0;
        int bandTop = -1, bandLeft = 0, bandRight = 0;
        for (int y = 0; y <= height; ++y) {
            uint32_t color = 0;
            int left = 0, right = 0;
            bool on = y < height && lineRun(fb + size_t(y) * stride, width, color, left, right);
            if (on && bandTop >= 0 && color == bandColor) {
                if (left < bandLeft) bandLeft = left;
                if (right > bandRight) bandRight = right;
                continue;
            }
            if (bandTop >= 0) {
                int h = y - bandTop;
                if (h >= 4 && h <= 24) {
                    int d = nearY < bandTop ? bandTop - nearY : nearY >= y ? nearY - y + 1 : 0;
                    if (d < bestDist) {
                        bestDist = d;
                        best = Bar{true, bandTop, h, bandLeft, bandRight};
                    }
                }
                bandTop = -1;
            }
            if (on) { bandTop = y; bandColor = color; bandLeft = left; bandRight = right; }
        }
        return best;
    }

private:
    enum State { Idle, Pending, Waiting };

    // Longest run of one colour on a line; true if it is long enough and not near-black.
    static bool lineRun(const uint32_t* line, int width, uint32_t& color, int& left, int& right) {
        int bestLen = 0, start = 0;
        for (int x = 1; x <= width; ++x) {
            if (x < width && (line[x] & 0xFFFFFF) == (line[start] & 0xFFFFFF)) continue;
            if (x - start > bestLen) { bestLen = x - start; color = line[start] & 0xFFFFFF; left = start; right = x - 1; }
            start = x;
        }
        if (bestLen * 2 < width) return false;
        int r = color >> 16 & 0xFF, g = color >> 8 & 0xFF, b = color & 0xFF;
        return r + g + b >= 0x60;
    }

    // Rows (bar heights) from the bar to the tapped line: negative = up.
    int rowsTo(const Bar& bar) const {
        if (tapY_ >= bar.top && tapY_ < bar.top + bar.height) return 0;
        int d = tapY_ - bar.top;
        return d < 0 ? -((-d + bar.height - 1) / bar.height) : d / bar.height;
    }

    uint8_t move(const Bar& bar, int rows) {
        dir_ = rows > 0 ? 1 : -1;
        lastTop_ = seenTop_ = bar.top;
        stable_ = 0;
        wait_ = kWaitFrames;
        state_ = Waiting;
        return hold(dir_ > 0 ? kDown : kUp);
    }
    uint8_t press(uint8_t b) { state_ = Idle; return hold(b); }
    uint8_t hold(uint8_t b) {
        held_ = b;
        hold_ = kHoldFrames - 1;
        release_ = 2;  // let go before the next press so the game sees a new one
        return b;
    }

    State state_ = Idle;
    int tapX_ = 0, tapY_ = 0;
    int dir_ = 0, lastTop_ = 0, seenTop_ = 0, stable_ = 0, wait_ = 0;
    int hold_ = 0, release_ = 0;
    uint8_t held_ = 0;
};

}  // namespace snr
