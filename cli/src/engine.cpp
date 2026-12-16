#include "engine.h"

#include "json.h"
#include "protocol.h"

#include <parakeet/engine.h>
#include <parakeet/fit.h>
#include <parakeet/log.h>

#include <ggml-backend.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace tp2 {

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::filesystem::path to_path(const std::string & utf8) {
#if defined(__cpp_char8_t)
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
#else
    return std::filesystem::u8path(utf8);
#endif
}

bool backend_compiled(const std::string & backend) {
    if (backend == "auto" || backend == "cpu") return true;
    const std::string want = backend == "metal" ? "mtl" : backend;  // ggml-metal registers as "MTL"
    for (std::size_t i = 0; i < ggml_backend_reg_count(); ++i) {
        const std::string name = lower(ggml_backend_reg_name(ggml_backend_reg_get(i)));
        if (name.rfind(want, 0) == 0 || (backend == "metal" && name.rfind("metal", 0) == 0)) return true;
    }
    return false;
}

void log_sink(enum ggml_log_level level, const char * text, void *) {
    if (text == nullptr) return;
    std::string msg(text);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();
    if (msg.empty()) return;
    LogLevel l = LogLevel::Debug;
    if (level == GGML_LOG_LEVEL_ERROR) l = LogLevel::Error;
    else if (level == GGML_LOG_LEVEL_WARN) l = LogLevel::Warn;
    else if (level == GGML_LOG_LEVEL_INFO) l = LogLevel::Info;
    Emitter::instance().diag(l, msg);
}

bool gpu_backend_compiled() {
    for (std::size_t i = 0; i < ggml_backend_reg_count(); ++i) {
        const std::string name = lower(ggml_backend_reg_name(ggml_backend_reg_get(i)));
        if (name != "cpu" && name != "blas") return true;
    }
    return false;
}

std::string executable_path() {
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return {};
    path.resize(std::strlen(path.c_str()));
    return path;
#else
    return {};
#endif
}

}  // namespace

void install_engine_log_sink() {
    parakeet_log_set(log_sink, nullptr);
    ggml_log_set(log_sink, nullptr);
}

std::string compiled_backends_json() {
    std::string out = "[";
    for (std::size_t i = 0; i < ggml_backend_reg_count(); ++i) {
        if (i) out += ',';
        json_escape(out, ggml_backend_reg_name(ggml_backend_reg_get(i)));
    }
    return out + "]";
}

bool load_engine(const EngineSettings & s, float audio_seconds, LoadedEngine & out, std::string & code,
                 std::string & message) {
    const std::string shown = json_string(s.model);
    std::error_code ec;
    const auto path = to_path(s.model);
    if (!std::filesystem::exists(path, ec)) {
        code = "model_not_found";
        message = "--model " + shown + " does not exist";
        return false;
    }
    if (!std::filesystem::is_regular_file(path, ec)) {
        code = "model_not_found";
        message = "--model " + shown + " is not a regular file";
        return false;
    }
    {
        std::ifstream in(path, std::ios::binary);
        char magic[4] = {0, 0, 0, 0};
        if (!in.read(magic, 4)) {
            code = "model_load_failed";
            message = "--model " + shown + " could not be read";
            return false;
        }
        if (std::string(magic, 4) != "GGUF") {
            code = "unsupported_model";
            message = "--model " + shown + " is not a GGUF file";
            return false;
        }
    }
    if (!backend_compiled(s.backend)) {
        code = "backend_unavailable";
        message = "--backend \"" + s.backend + "\" is not compiled into this executable; compiled: " +
                  compiled_backends_json();
        return false;
    }

    parakeet::FitOptions fo;
    fo.model_gguf_path = s.model;
    fo.n_threads = s.threads;
    fo.backend = s.backend;
    fo.n_gpu_layers = s.backend == "cpu" ? 0 : 1;
    fo.audio_seconds = audio_seconds;
    const parakeet::FitResult fit = parakeet::fit_params(fo);
    if (fit.status == parakeet::FitStatus::Error) {
        if (s.backend != "auto" && s.backend != "cpu" && fit.reason.find("backend") != std::string::npos) {
            code = "backend_unavailable";
            message = "--backend \"" + s.backend + "\" has no usable device on this machine (" + fit.reason + ")";
            return false;
        }
        code = fit.model_type.empty() ? "unsupported_model" : "model_load_failed";
        message = "--model " + shown + " failed validation: " + fit.reason;
        return false;
    }
    out.model_type = fit.model_type;
    out.model_variant = fit.model_variant;
    out.device_name = fit.device_name;
    out.fits = fit.fits;
    out.fit_reason = fit.reason;
    out.required_bytes = fit.ggml_required_bytes;
    out.free_bytes = fit.device_free_bytes;
    if (fit.model_type == "sortformer" || fit.model_type == "nemotron-diarization") {
        code = "unsupported_model";
        message = "--model " + shown + " is a diarization model (" + fit.model_type + "), not a transcription model";
        return false;
    }
    if (s.language != "auto" && fit.model_variant.rfind("transcribepsy", 0) != 0) {
        code = "invalid_language";
        message = "--language \"" + s.language + "\" requires a TranscribePsy EU model; --model " + shown +
                  " has variant \"" + fit.model_variant + "\" (use --language auto)";
        return false;
    }
    if (!fit.fits && s.require_fit) {
        code = "insufficient_memory";
        message = "--model " + shown + " does not fit on " + fit.device_name + ": " + fit.reason;
        return false;
    }

    parakeet::EngineOptions eo;
    eo.model_gguf_path = s.model;  // UTF-8; the Windows manifest selects the UTF-8 code page
    eo.n_threads = s.threads;
    eo.backend = s.backend;
    eo.n_gpu_layers = s.backend == "cpu" ? 0 : 1;
    eo.language = s.language;
    eo.prewarm = s.prewarm;
    const auto t0 = std::chrono::steady_clock::now();
    try {
        out.engine = std::make_unique<parakeet::Engine>(eo);
    } catch (const std::exception & e) {
        code = (s.backend != "auto" && s.backend != "cpu") ? "backend_unavailable" : "model_load_failed";
        message = "--model " + shown + " with --backend \"" + s.backend + "\" failed to load: " + e.what();
        return false;
    }
    out.load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!out.engine->is_transcription_model()) {
        code = "unsupported_model";
        message = "--model " + shown + " is not a transcription model (" + out.engine->model_type() + ")";
        return false;
    }
    out.model_type = out.engine->model_type();
    out.backend = out.engine->backend_name();
    out.backend_fallback = out.engine->gpu_unsupported();
    if (s.backend == "auto" && gpu_backend_compiled() && lower(out.backend).rfind("cpu", 0) == 0) {
        // A GPU backend is compiled in but the engine runs on CPU: never silent.
        out.backend_fallback = true;
        out.fallback_reason = "the GPU backend could not be initialized; see stderr diagnostics";
#if defined(__APPLE__)
        const std::string exe = executable_path();
        if (exe.find('\'') != std::string::npos || exe.find('"') != std::string::npos)
            out.fallback_reason = "Metal could not compile its shaders because the executable path contains a quote "
                                  "character (" + json_string(exe) + "); move the component to a path without quotes";
#endif
    }
    return true;
}

}  // namespace tp2
