#include "audio_out.h"

#include <algorithm>
#include <cstring>

AudioOut::AudioOut(int sampleRate) : rate_(sampleRate), capacity_(size_t(sampleRate) / 2) {
    ring_.resize(capacity_ * 2);
    open();
}

AudioOut::~AudioOut() { close(); }

void AudioOut::open() {
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, rate_);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setDataCallback(b, &AudioOut::onData, this);
    AAudioStreamBuilder_setErrorCallback(b, &AudioOut::onError, this);
    AAudioStream* s = nullptr;
    if (AAudioStreamBuilder_openStream(b, &s) == AAUDIO_OK) {
        if (AAudioStream_requestStart(s) == AAUDIO_OK) stream_ = s;
        else AAudioStream_close(s);
    }
    AAudioStreamBuilder_delete(b);
}

void AudioOut::close() {
    if (!stream_) return;
    AAudioStream_requestStop(stream_);
    AAudioStream_close(stream_);
    stream_ = nullptr;
}

void AudioOut::push(const int16_t* samples, size_t frames) {
    if (lost_.exchange(false)) {  // reopen on the new default device
        close();
        open();
    }
    uint64_t w = written_.load(std::memory_order_relaxed);
    uint64_t queued = w - read_.load(std::memory_order_acquire);
    // Keep at most ~100 ms queued: more is latency, and the ring would overflow.
    size_t limit = size_t(rate_) / 10;
    if (queued + frames > limit) return;
    for (size_t i = 0; i < frames; ++i) {
        size_t at = size_t((w + i) % capacity_) * 2;
        ring_[at] = samples[2 * i];
        ring_[at + 1] = samples[2 * i + 1];
    }
    written_.store(w + frames, std::memory_order_release);
}

aaudio_data_callback_result_t AudioOut::onData(AAudioStream*, void* self, void* data, int32_t frames) {
    auto* a = static_cast<AudioOut*>(self);
    auto* out = static_cast<int16_t*>(data);
    uint64_t r = a->read_.load(std::memory_order_relaxed);
    uint64_t avail = a->written_.load(std::memory_order_acquire) - r;
    // After running dry (start, pause), wait for ~40 ms so frame-timing jitter doesn't click.
    if (!a->playing_ && avail >= uint64_t(a->rate_) / 25) a->playing_ = true;
    size_t n = a->playing_ ? size_t(std::min<uint64_t>(avail, uint64_t(frames))) : 0;
    if (a->playing_ && n < size_t(frames)) a->playing_ = false;
    for (size_t i = 0; i < n; ++i) {
        size_t at = size_t((r + i) % a->capacity_) * 2;
        out[2 * i] = a->ring_[at];
        out[2 * i + 1] = a->ring_[at + 1];
    }
    std::memset(out + 2 * n, 0, (size_t(frames) - n) * 2 * sizeof(int16_t));
    a->read_.store(r + n, std::memory_order_release);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void AudioOut::onError(AAudioStream*, void* self, aaudio_result_t error) {
    if (error == AAUDIO_ERROR_DISCONNECTED) static_cast<AudioOut*>(self)->lost_ = true;
}
