#include "fm.h"

#include "ymfm_opn.h"

#include <algorithm>

namespace snr {

struct Fm::Chip : ymfm::ymfm_interface {
    ymfm::ym2612 ym{*this};
    uint64_t time = 0;                  // main cycles the chip has run to
    int64_t timerAt[2] = {-1, -1};      // when each timer fires, in main cycles (-1 = off)
    // DC blocker (as the console's output capacitors): the chip's DAC idles at an offset.
    float lastIn[2] = {}, lastOut[2] = {};

    void ymfm_set_timer(uint32_t t, int32_t clocks) override {
        if (t < 2) timerAt[t] = clocks < 0 ? -1 : int64_t(time) + clocks;
    }

    // Runs to `now` in whole samples, firing timers on the way.
    void sync(uint64_t now, std::vector<int16_t>& out) {
        while (time + kCyclesPerSample <= now) {
            for (uint32_t t = 0; t < 2; ++t)
                if (timerAt[t] >= 0 && timerAt[t] <= int64_t(time)) {
                    timerAt[t] = -1;
                    m_engine->engine_timer_expired(t);  // may re-arm the timer
                }
            ymfm::ym2612::output_data o;
            ym.generate(&o);
            for (int c = 0; c < 2; ++c) {
                float x = float(o.data[c]);
                float y = x - lastIn[c] + 0.9995f * lastOut[c];
                lastIn[c] = x;
                lastOut[c] = y;
                out.push_back(int16_t(std::clamp(int(y), -32768, 32767)));
            }
            time += kCyclesPerSample;
        }
    }
};

Fm::Fm() : chip_(new Chip()) { reset(); }
Fm::~Fm() = default;

void Fm::reset() {
    chip_->ym.reset();
    chip_->time = 0;
    chip_->timerAt[0] = chip_->timerAt[1] = -1;
    // Start the DC blocker at the idle level so there is no thump at power-on.
    ymfm::ym2612::output_data o;
    chip_->ym.generate(&o);
    for (int c = 0; c < 2; ++c) {
        chip_->lastIn[c] = float(o.data[c]);
        chip_->lastOut[c] = 0;
    }
    pending_.clear();
    writes_ = 0;
}

uint8_t Fm::read(uint32_t port, uint64_t now) {
    chip_->sync(now, pending_);
    return chip_->ym.read(port & 3);
}

void Fm::write(uint32_t port, uint8_t v, uint64_t now) {
    chip_->sync(now, pending_);
    chip_->ym.write(port & 3, v);
    ++writes_;
}

void Fm::run(uint64_t now, std::vector<int16_t>& out) {
    out.insert(out.end(), pending_.begin(), pending_.end());
    pending_.clear();
    chip_->sync(now, out);
}

}  // namespace snr
