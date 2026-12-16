// miniaudio is compiled into this translation unit only (static, no DLL).
// Backends are restricted to the native ones so nothing else is probed:
//   macOS   -> Core Audio (frameworks: CoreAudio, AudioToolbox, AudioUnit)
//   Windows -> WASAPI shared mode (system DLLs: ole32, avrt)
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_COREAUDIO
#define MA_ENABLE_WASAPI
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include "audio.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace tp2 {

// ------------------------------------------------------------- AudioQueue ----
void AudioQueue::push(const float * data, std::size_t n) {
    {
        std::unique_lock<std::mutex> lock(mu_);
        if (closed_) return;
        if (!drop_oldest_) {
            writable_.wait(lock, [&] { return closed_ || q_.size() + n <= max_; });
            if (closed_) return;
        }
        q_.insert(q_.end(), data, data + n);
        if (drop_oldest_ && q_.size() > max_) {
            const std::size_t excess = q_.size() - max_;
            q_.erase(q_.begin(), q_.begin() + static_cast<std::ptrdiff_t>(excess));
            dropped_ += excess;
        }
    }
    readable_.notify_one();
}

std::size_t AudioQueue::pop(std::vector<float> & out, std::size_t n, int timeout_ms) {
    std::unique_lock<std::mutex> lock(mu_);
    readable_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return q_.size() >= n || closed_; });
    const std::size_t k = q_.size() < n ? (closed_ ? q_.size() : 0) : n;
    out.assign(q_.begin(), q_.begin() + static_cast<std::ptrdiff_t>(k));
    q_.erase(q_.begin(), q_.begin() + static_cast<std::ptrdiff_t>(k));
    lock.unlock();
    writable_.notify_all();
    return k;
}

std::size_t AudioQueue::backlog() {
    std::lock_guard<std::mutex> lock(mu_);
    return q_.size();
}

void AudioQueue::close() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        closed_ = true;
    }
    readable_.notify_all();
    writable_.notify_all();
}

bool AudioQueue::drained() {
    std::lock_guard<std::mutex> lock(mu_);
    return closed_ && q_.empty();
}

std::uint64_t AudioQueue::dropped() {
    std::lock_guard<std::mutex> lock(mu_);
    return dropped_;
}

namespace {

#ifdef _WIN32
std::wstring widen(const std::string & s) {
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, w.data(), n);
    w.pop_back();
    return w;
}
std::string narrow(const wchar_t * w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    s.pop_back();
    return s;
}
#endif

// Stable backend identifier: the Core Audio device UID or the WASAPI endpoint id.
std::string device_id_string(const ma_device_id & id) {
#if defined(__APPLE__)
    return std::string(id.coreaudio);
#elif defined(_WIN32)
    return narrow(reinterpret_cast<const wchar_t *>(id.wasapi));
#else
    (void) id;
    return {};
#endif
}

ma_result init_decoder(const std::string & path, ma_decoder & decoder) {
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, kSampleRate);
#ifdef _WIN32
    const std::wstring w = widen(path);
    if (w.empty()) return MA_INVALID_ARGS;
    return ma_decoder_init_file_w(w.c_str(), &cfg, &decoder);
#else
    return ma_decoder_init_file(path.c_str(), &cfg, &decoder);
#endif
}

struct Context {
    ma_context ctx{};
    bool ok = false;
    Context() { ok = ma_context_init(nullptr, 0, nullptr, &ctx) == MA_SUCCESS; }
    ~Context() {
        if (ok) ma_context_uninit(&ctx);
    }
};

// ------------------------------------------------------------- microphone ----
class MicSource final : public AudioSource {
public:
    MicSource(const SourceOptions & o, AudioQueue & q) : opts_(o), queue_(q) {}
    ~MicSource() override { stop(); }

    bool start(std::string & code, std::string & message) override {
        if (!context_.ok) {
            code = "audio_unavailable";
            message = "no audio backend could be initialised";
            return false;
        }
        ma_device_info * capture = nullptr;
        ma_uint32 n_capture = 0;
        if (ma_context_get_devices(&context_.ctx, nullptr, nullptr, &capture, &n_capture) != MA_SUCCESS) {
            code = "audio_unavailable";
            message = "audio capture devices could not be enumerated";
            return false;
        }
        const ma_device_info * selected = nullptr;
        if (opts_.device != "default") {
            for (ma_uint32 i = 0; i < n_capture; ++i)
                if (device_id_string(capture[i].id) == opts_.device) selected = &capture[i];
            if (!selected) {
                code = "device_not_found";
                message = "no capture device has id \"" + opts_.device + "\"; run devices for valid ids";
                return false;
            }
        } else if (n_capture == 0) {
            code = "device_not_found";
            message = "no capture device is available";
            return false;
        }
        ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
        cfg.capture.format = ma_format_f32;  // miniaudio mixes channels and resamples
        cfg.capture.channels = 1;
        cfg.sampleRate = kSampleRate;
        cfg.capture.pDeviceID = selected ? &selected->id : nullptr;
        cfg.periodSizeInMilliseconds = 20;
        cfg.resampling.linear.lpfOrder = 8;
        cfg.dataCallback = &MicSource::callback;
        cfg.pUserData = this;
        if (ma_device_init(&context_.ctx, &cfg, &device_) != MA_SUCCESS) {
            code = "device_open_failed";
            message = "could not open the capture device (macOS: check the host application's microphone "
                      "permission; Windows: Settings > Privacy > Microphone)";
            return false;
        }
        initialized_ = true;
        name_ = device_.capture.name;
        ma_device_info info{};
        if (ma_device_get_info(&device_, ma_device_type_capture, &info) == MA_SUCCESS)
            id_ = device_id_string(info.id);
        if (ma_device_start(&device_) != MA_SUCCESS) {
            code = "device_start_failed";
            message = "could not start the capture device \"" + name_ + "\"";
            return false;
        }
        return true;
    }

    void stop() override {
        if (initialized_) {
            ma_device_uninit(&device_);  // joins the capture thread
            initialized_ = false;
        }
        queue_.close();
    }

    std::string device_id() const override { return id_.empty() ? opts_.device : id_; }
    std::string device_name() const override { return name_; }

private:
    static void callback(ma_device * dev, void *, const void * input, ma_uint32 frames) {
        auto * self = static_cast<MicSource *>(dev->pUserData);
        if (input && frames) self->queue_.push(static_cast<const float *>(input), frames);
    }
    SourceOptions opts_;
    AudioQueue & queue_;
    Context context_;
    ma_device device_{};
    bool initialized_ = false;
    std::string name_, id_;
};

// ------------------------------------------------------------------- file ----
class FileSource final : public AudioSource {
public:
    FileSource(const SourceOptions & o, AudioQueue & q) : opts_(o), queue_(q) {}
    ~FileSource() override { stop(); }

    bool start(std::string & code, std::string & message) override {
        if (init_decoder(opts_.file, decoder_) != MA_SUCCESS) {
            code = "file_open_failed";
            message = "could not open or decode audio file \"" + opts_.file + "\"";
            return false;
        }
        open_ = true;
        worker_ = std::thread([this] { run(); });
        return true;
    }

    void stop() override {
        cancel_ = true;
        queue_.close();  // releases a blocked push
        if (worker_.joinable()) worker_.join();
        if (open_) {
            ma_decoder_uninit(&decoder_);
            open_ = false;
        }
    }

    std::string device_name() const override { return opts_.file; }

private:
    void run() {
        constexpr ma_uint64 kBlock = kSampleRate / 50;
        float buf[kBlock];
        auto next = std::chrono::steady_clock::now();
        while (!cancel_) {
            ma_uint64 got = 0;
            if (ma_decoder_read_pcm_frames(&decoder_, buf, kBlock, &got) != MA_SUCCESS || got == 0) break;
            queue_.push(buf, static_cast<std::size_t>(got));
            if (opts_.realtime) {
                next += std::chrono::milliseconds(20);
                std::this_thread::sleep_until(next);
            }
        }
        queue_.close();  // EOF: the session drains and finalizes
    }
    SourceOptions opts_;
    AudioQueue & queue_;
    ma_decoder decoder_{};
    bool open_ = false;
    std::atomic<bool> cancel_{false};
    std::thread worker_;
};

// ------------------------------------------------------------------ stdin ----
// stdin carries audio only; there is no JSON control channel in this mode.
class StdinSource final : public AudioSource {
public:
    StdinSource(const SourceOptions & o, AudioQueue & q) : opts_(o), queue_(q) {}
    ~StdinSource() override { stop(); }

    bool start(std::string &, std::string &) override {
#ifdef _WIN32
        _setmode(_fileno(stdin), _O_BINARY);
#endif
        worker_ = std::thread([this] { run(); });
        return true;
    }
    void stop() override {
        queue_.close();
        // fread() cannot be interrupted portably; the host ends the stream by
        // closing stdin. The thread is detached and reclaimed at process exit.
        if (worker_.joinable()) worker_.detach();
    }
    std::string device_name() const override { return "stdin:" + opts_.pcm_format; }
    bool input_truncated() const override { return truncated_; }

private:
    void run() {
        const bool f32 = opts_.pcm_format == "f32le";
        const std::size_t width = f32 ? 4 : 2;
        unsigned char raw[320 * 4];
        float samples[320];
        std::size_t carry = 0;  // bytes of a partial sample kept between reads
        while (true) {
            const std::size_t got = std::fread(raw + carry, 1, 320 * width - carry, stdin);
            if (got == 0) break;
            const std::size_t total = carry + got;
            const std::size_t n = total / width;
            for (std::size_t i = 0; i < n; ++i) {
                const unsigned char * p = raw + i * width;
                if (f32) {
                    std::uint32_t bits = static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                                         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
                    float v;
                    std::memcpy(&v, &bits, sizeof v);
                    samples[i] = v;
                } else {
                    const auto v = static_cast<std::int16_t>(static_cast<std::uint16_t>(p[0] | (p[1] << 8)));
                    samples[i] = static_cast<float>(v) / 32768.0f;
                }
            }
            carry = total - n * width;
            if (carry) std::memmove(raw, raw + n * width, carry);
            if (n) queue_.push(samples, n);
        }
        if (carry) truncated_ = true;
        queue_.close();
    }
    SourceOptions opts_;
    AudioQueue & queue_;
    std::thread worker_;
    std::atomic<bool> truncated_{false};
};

}  // namespace

std::unique_ptr<AudioSource> make_source(const SourceOptions & o, AudioQueue & q) {
    if (o.kind == "mic") return std::make_unique<MicSource>(o, q);
    if (o.kind == "file") return std::make_unique<FileSource>(o, q);
    if (o.kind == "stdin") return std::make_unique<StdinSource>(o, q);
    return nullptr;
}

bool list_capture_devices(std::vector<DeviceInfo> & out, std::string & error) {
    out.clear();
    Context c;
    if (!c.ok) {
        error = "no audio backend could be initialised";
        return false;
    }
    ma_device_info * capture = nullptr;
    ma_uint32 n_capture = 0;
    if (ma_context_get_devices(&c.ctx, nullptr, nullptr, &capture, &n_capture) != MA_SUCCESS) {
        error = "audio capture devices could not be enumerated";
        return false;
    }
    for (ma_uint32 i = 0; i < n_capture; ++i)
        out.push_back({device_id_string(capture[i].id), capture[i].name, capture[i].isDefault != 0});
    return true;
}

bool read_audio_file(const std::string & path, std::vector<float> & samples, std::string & error) {
    samples.clear();
    ma_decoder decoder;
    if (init_decoder(path, decoder) != MA_SUCCESS) {
        error = "could not open or decode audio file \"" + path + "\"";
        return false;
    }
    float buf[4096];
    while (true) {
        ma_uint64 got = 0;
        if (ma_decoder_read_pcm_frames(&decoder, buf, 4096, &got) != MA_SUCCESS || got == 0) break;
        samples.insert(samples.end(), buf, buf + got);
    }
    ma_decoder_uninit(&decoder);
    if (samples.empty()) {
        error = "audio file \"" + path + "\" contains no samples";
        return false;
    }
    return true;
}

}  // namespace tp2
