// Audio front-end (docs/audio.md). Every source delivers 16 kHz mono float32
// into one bounded AudioQueue.
//
//   mic    miniaudio capture: Core Audio (AUHAL) on macOS, WASAPI shared mode on
//          Windows. Overrun policy: drop the oldest queued audio, count it, and
//          let the session report it (never silent).
//   stdin  raw PCM pushed by the host: s16le or f32le, 16 kHz mono. Back-pressure
//          (the reader blocks while the queue is full); EOF ends the session.
//   file   miniaudio decoder (WAV/FLAC/MP3), resampled; paced at 1x or as fast
//          as inference allows. Back-pressure, no drops.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace tp2 {

constexpr int kSampleRate = 16000;

class AudioQueue {
public:
    AudioQueue(std::size_t max_samples, bool drop_oldest) : max_(max_samples), drop_oldest_(drop_oldest) {}

    void push(const float * data, std::size_t n);
    // Blocks until `n` samples are available, the queue is closed, or timeout.
    // Returns the number of samples copied (< n only when closed or timed out).
    std::size_t pop(std::vector<float> & out, std::size_t n, int timeout_ms);
    std::size_t backlog();
    void close();
    bool drained();          // closed and empty
    std::uint64_t dropped(); // samples discarded by drop-oldest overrun

private:
    std::mutex mu_;
    std::condition_variable readable_, writable_;
    std::deque<float> q_;
    std::size_t max_;
    bool drop_oldest_;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;
};

struct SourceOptions {
    std::string kind = "mic";       // mic | stdin | file
    std::string device = "default"; // "default" or a device id from list_devices
    std::string file;
    bool realtime = true;           // file pacing
    std::string pcm_format = "s16le";
};

class AudioSource {
public:
    virtual ~AudioSource() = default;
    // On failure sets an error code (see protocol.cpp exit_code_for) and message.
    virtual bool start(std::string & code, std::string & message) = 0;
    // Stops delivering audio and closes the queue. Idempotent.
    virtual void stop() = 0;
    virtual std::string device_id() const { return {}; }
    virtual std::string device_name() const { return {}; }
    // stdin: the stream ended inside a sample (byte count not a multiple of the sample width).
    virtual bool input_truncated() const { return false; }
};

std::unique_ptr<AudioSource> make_source(const SourceOptions & opts, AudioQueue & queue);

struct DeviceInfo {
    std::string id;
    std::string name;
    bool is_default = false;
};
// Capture devices. Returns false with a message when no audio backend is usable.
bool list_capture_devices(std::vector<DeviceInfo> & out, std::string & error);

// Whole-file decode to 16 kHz mono float32 (transcribe command).
bool read_audio_file(const std::string & path, std::vector<float> & samples, std::string & error);

}  // namespace tp2
