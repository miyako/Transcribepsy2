#include "protocol.h"

#include "json.h"

#include <cmath>

namespace tp2 {

int exit_code_for(std::string_view code) {
    if (code == "invalid_arguments" || code == "backend_unavailable" || code == "invalid_language")
        return kExitArguments;
    if (code == "model_not_found" || code == "model_load_failed" || code == "unsupported_model" ||
        code == "insufficient_memory")
        return kExitModel;
    if (code == "device_not_found" || code == "device_open_failed" || code == "device_start_failed" ||
        code == "permission_denied" || code == "audio_unavailable" || code == "file_open_failed" ||
        code == "unsupported_source")
        return kExitAudio;
    return kExitRuntime;
}

Frame::Frame(std::string_view kind) : kind_(kind) {}

void Frame::key(std::string_view k) {
    body_ += ',';
    json_escape(body_, k);
    body_ += ':';
}

Frame & Frame::str(std::string_view k, std::string_view value) {
    key(k);
    json_escape(body_, value);
    return *this;
}

Frame & Frame::integer(std::string_view k, long long value) {
    key(k);
    body_ += std::to_string(value);
    return *this;
}

Frame & Frame::real(std::string_view k, double value, int decimals) {
    key(k);
    if (!std::isfinite(value)) {
        body_ += "null";
        return *this;
    }
    char tmp[64];
    std::snprintf(tmp, sizeof tmp, "%.*f", decimals, value);
    body_ += tmp;
    return *this;
}

Frame & Frame::boolean(std::string_view k, bool value) {
    key(k);
    body_ += value ? "true" : "false";
    return *this;
}

Frame & Frame::null(std::string_view k) {
    key(k);
    body_ += "null";
    return *this;
}

Frame & Frame::raw(std::string_view k, std::string_view json) {
    key(k);
    body_ += json;
    return *this;
}

std::string Frame::finish(long long seq, std::string_view session) const {
    std::string line = "{\"protocol\":1,\"kind\":";
    json_escape(line, kind_);
    line += ",\"seq\":";
    line += std::to_string(seq);
    if (!session.empty()) {
        line += ",\"session\":";
        json_escape(line, session);
    }
    line += body_;
    line += "}\n";
    return line;
}

bool parse_log_level(std::string_view text, LogLevel & out) {
    if (text == "error") out = LogLevel::Error;
    else if (text == "warn") out = LogLevel::Warn;
    else if (text == "info") out = LogLevel::Info;
    else if (text == "debug") out = LogLevel::Debug;
    else return false;
    return true;
}

Emitter & Emitter::instance() {
    static Emitter e;
    return e;
}

void Emitter::set_session(std::string session) {
    std::lock_guard<std::mutex> lock(mu_);
    session_ = std::move(session);
}

void Emitter::set_log_level(LogLevel level) { level_ = level; }

void Emitter::redirect(std::FILE * out, std::FILE * err) {
    std::lock_guard<std::mutex> lock(mu_);
    out_ = out;
    err_ = err;
    seq_ = 0;
}

long long Emitter::last_seq() {
    std::lock_guard<std::mutex> lock(mu_);
    return seq_;
}

void Emitter::emit(const Frame & frame) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string line = frame.finish(++seq_, session_);
    if (line.size() > kMaxFrame) {
        const std::size_t size = line.size();
        line = Frame("error")
                   .str("code", "frame_too_large")
                   .str("message", "a " + frame.kind() + " frame of " + std::to_string(size) +
                                       " bytes exceeded the 262144-byte limit and was not written")
                   .boolean("fatal", false)
                   .finish(seq_, session_);
        const std::string note = "transcribepsy2-cli: error: frame_too_large: " + frame.kind() + "\n";
        std::fwrite(note.data(), 1, note.size(), err_);
        std::fflush(err_);
    }
    if (std::fwrite(line.data(), 1, line.size(), out_) != line.size() || std::fflush(out_) != 0)
        broken_ = true;
}

void Emitter::error(std::string_view code, std::string_view message, bool fatal, std::string_view id) {
    Frame f("error");
    f.str("code", code).str("message", message).boolean("fatal", fatal);
    if (!id.empty()) f.str("id", id);
    emit(f);
    diag(LogLevel::Error, std::string(code) + ": " + std::string(message));
}

void Emitter::warning(std::string_view code, std::string_view message) {
    emit(Frame("warning").str("code", code).str("message", message));
    diag(LogLevel::Warn, std::string(code) + ": " + std::string(message));
}

void Emitter::diag(LogLevel level, std::string_view message) {
    if (level > level_) return;
    static const char * const names[] = {"error", "warn", "info", "debug"};
    std::string line = "transcribepsy2-cli: ";
    line += names[static_cast<int>(level)];
    line += ": ";
    // Diagnostics are single-line; keep stderr parseable line by line.
    for (char c : message) line += (c == '\n' || c == '\r') ? ' ' : c;
    line += '\n';
    std::lock_guard<std::mutex> lock(mu_);
    std::fwrite(line.data(), 1, line.size(), err_);
    std::fflush(err_);
}

}  // namespace tp2
