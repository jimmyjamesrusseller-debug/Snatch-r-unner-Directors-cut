// Plays the game's sound through AAudio. The emulation thread pushes each frame's samples into a
// ring buffer; the audio callback pulls from it and plays silence when it runs dry (paused game).
#pragma once

#include <aaudio/AAudio.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

class AudioOut {
public:
    explicit AudioOut(int sampleRate);
    ~AudioOut();
    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;

    // Queues interleaved stereo samples. Drops them if the queue already holds enough
    // (the game runs on its own clock, slightly off the audio clock).
    void push(const int16_t* samples, size_t frames);

private:
    void open();
    void close();
    static aaudio_data_callback_result_t onData(AAudioStream*, void* self, void* data, int32_t frames);
    static void onError(AAudioStream*, void* self, aaudio_result_t error);

    const int rate_;
    AAudioStream* stream_ = nullptr;
    std::atomic<bool> lost_{false};  // the device went away (e.g. headphones unplugged)

    // Single producer (emulation thread), single consumer (audio callback). Positions count
    // stereo frames and only grow.
    std::vector<int16_t> ring_;
    size_t capacity_;  // in stereo frames
    std::atomic<uint64_t> written_{0}, read_{0};
    bool playing_ = false;  // callback only: false after running dry, until enough is queued again
};
