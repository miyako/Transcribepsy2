// NDJSON protocol v1 (see docs/protocol.md).
//
//   stdout: protocol frames only. One JSON object per line, LF-terminated,
//           written with one fwrite + fflush under a mutex.
//   stderr: plain-text diagnostics only ("transcribepsy2-cli: <level>: ...").
//
// Every frame carries {"protocol":1,"kind":...,"seq":n}; `seq` is strictly
// increasing per process. Frames of the `serve` command also carry `session`.
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>

namespace tp2 {

constexpr int kProtocol = 1;
constexpr std::size_t kMaxFrame = 256 * 1024;

// Exit codes (docs/cli.md).
enum Exit : int {
    kExitOk = 0,
    kExitArguments = 2,   // invalid arguments or configuration
    kExitModel = 3,       // model missing, unreadable, incompatible or failed to load
    kExitAudio = 4,       // audio device, permission, capture or input file failure
    kExitRuntime = 5,     // inference, protocol or internal failure
};

// Exit code for a fatal error code (unknown codes map to kExitRuntime).
int exit_code_for(std::string_view error_code);

// Builder: Frame("final").str("text", t).integer("t0", 10).
class Frame {
public:
    explicit Frame(std::string_view kind);
    Frame & str(std::string_view key, std::string_view value);
    Frame & integer(std::string_view key, long long value);
    Frame & real(std::string_view key, double value, int decimals = 3);
    Frame & boolean(std::string_view key, bool value);
    Frame & null(std::string_view key);
    Frame & raw(std::string_view key, std::string_view json);  // pre-encoded JSON value
    const std::string & kind() const { return kind_; }
    // Serialized line: envelope fields first, then the body, then LF.
    std::string finish(long long seq, std::string_view session) const;

private:
    void key(std::string_view k);
    std::string kind_;
    std::string body_;
};

enum class LogLevel { Error = 0, Warn = 1, Info = 2, Debug = 3 };
bool parse_log_level(std::string_view text, LogLevel & out);

class Emitter {
public:
    static Emitter & instance();

    void set_session(std::string session);
    void set_log_level(LogLevel level);
    LogLevel log_level() const { return level_; }

    // Writes one frame to stdout. Frames over kMaxFrame are replaced by a
    // nonfatal `error` frame with code frame_too_large naming the dropped kind.
    void emit(const Frame & frame);
    // Fatal or nonfatal structured error on stdout, mirrored to stderr.
    void error(std::string_view code, std::string_view message, bool fatal,
               std::string_view id = {});
    void warning(std::string_view code, std::string_view message);
    // stderr diagnostics.
    void diag(LogLevel level, std::string_view message);
    long long last_seq();
    // True once a stdout write failed (for example the host closed the pipe).
    bool output_broken() const { return broken_.load(); }

    // Test hook: redirect output streams.
    void redirect(std::FILE * out, std::FILE * err);

private:
    Emitter() = default;
    std::mutex mu_;
    long long seq_ = 0;
    std::string session_;
    LogLevel level_ = LogLevel::Warn;
    std::FILE * out_ = stdout;
    std::FILE * err_ = stderr;
    std::atomic<bool> broken_{false};
};

}  // namespace tp2
