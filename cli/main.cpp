// transcribepsy2-cli: QVAC TranscribePsy2 transcription for the TranscribePsy2
// 4D component. See docs/cli.md and docs/protocol.md.
//
//   transcribepsy2-cli --version | --help
//   transcribepsy2-cli devices
//   transcribepsy2-cli permission [--request]
//   transcribepsy2-cli check --model <gguf> [options]
//   transcribepsy2-cli transcribe --model <gguf> --wav <audio> [options]
//   transcribepsy2-cli serve --model <gguf> [options]

#include "audio.h"
#include "engine.h"
#include "json.h"
#include "options.h"
#include "permission.h"
#include "protocol.h"
#include "session.h"

#include <parakeet/engine.h>

#include <csignal>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace {

constexpr std::string_view kVersion = "21.0.1";

using tp2::Emitter;
using tp2::Frame;

#ifdef _WIN32
BOOL WINAPI on_console_ctrl(DWORD) {
    tp2::g_signal_stop = true;
    return TRUE;
}
#else
extern "C" void on_signal(int) { tp2::g_signal_stop = true; }
#endif

void install_handlers() {
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_ctrl, TRUE);
    // LF-only framing: no CRLF translation on the protocol streams.
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#else
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);  // host went away: writes fail and the session stops
#endif
}

int fatal(const std::string & code, const std::string & message) {
    Emitter::instance().error(code, message, true);
    return tp2::exit_code_for(code);
}

int run_devices() {
    std::vector<tp2::DeviceInfo> devices;
    std::string error;
    if (!tp2::list_capture_devices(devices, error)) return fatal("audio_unavailable", error);
    std::string list = "[";
    for (std::size_t i = 0; i < devices.size(); ++i) {
        if (i) list += ',';
        list += "{\"id\":" + tp2::json_string(devices[i].id) + ",\"name\":" + tp2::json_string(devices[i].name) +
                ",\"kind\":\"capture\",\"isDefault\":" + (devices[i].is_default ? "true" : "false") + "}";
    }
    list += "]";
    Emitter::instance().emit(Frame("devices").raw("devices", list));
    return tp2::kExitOk;
}

int run_permission(const tp2::Command & c) {
    const bool supported = tp2::microphone_request_supported();
    const std::string status = c.request ? tp2::request_microphone_access() : tp2::microphone_authorization();
    Emitter::instance().emit(Frame("permission")
                                 .str("microphone", status)
                                 .boolean("requested", c.request && supported)
                                 .boolean("requestSupported", supported));
    return tp2::kExitOk;
}

int run_check(const tp2::Command & c) {
    tp2::LoadedEngine engine;
    std::string code, message;
    if (!tp2::load_engine(c.engine, 20.0f, engine, code, message)) return fatal(code, message);
    if (!engine.fits)
        Emitter::instance().warning("insufficient_memory",
                                    "memory-fit projection failed on " + engine.device_name + ": " + engine.fit_reason);
    if (engine.backend_fallback)
        Emitter::instance().warning("backend_fallback", "requested backend \"" + c.engine.backend + "\", effective backend \"" +
                                                            engine.backend + "\": " + engine.fallback_reason);
    Emitter::instance().emit(Frame("check")
                                 .str("model", c.engine.model)
                                 .str("modelType", engine.model_type)
                                 .str("modelVariant", engine.model_variant)
                                 .str("backend", engine.backend)
                                 .str("requestedBackend", c.engine.backend)
                                 .boolean("backendFallback", engine.backend_fallback)
                                 .str("languageRoute", c.engine.language)
                                 .str("device", engine.device_name)
                                 .boolean("fits", engine.fits)
                                 .integer("requiredBytes", static_cast<long long>(engine.required_bytes))
                                 .integer("freeBytes", static_cast<long long>(engine.free_bytes))
                                 .real("loadMs", engine.load_ms, 1)
                                 .raw("strategies", "[\"vad-utterance\"]")
                                 .raw("compiledBackends", tp2::compiled_backends_json()));
    return tp2::kExitOk;
}

int run_transcribe(const tp2::Command & c) {
    std::vector<float> samples;
    std::string error;
    if (!tp2::read_audio_file(c.wav, samples, error)) return fatal("file_open_failed", "--wav: " + error);
    const double audio_ms = static_cast<double>(samples.size()) * 1000.0 / tp2::kSampleRate;
    tp2::LoadedEngine engine;
    std::string code, message;
    if (!tp2::load_engine(c.engine, static_cast<float>(audio_ms / 1000.0), engine, code, message))
        return fatal(code, message);
    if (engine.backend_fallback)
        Emitter::instance().warning("backend_fallback", "requested backend \"" + c.engine.backend + "\", effective backend \"" +
                                                            engine.backend + "\": " + engine.fallback_reason);
    parakeet::EngineResult r;
    try {
        r = engine.engine->transcribe_samples(samples.data(), static_cast<int>(samples.size()), tp2::kSampleRate);
    } catch (const std::exception & e) {
        return fatal("inference_failed", std::string("--wav ") + tp2::json_string(c.wav) + " failed: " + e.what());
    }
    Emitter::instance().emit(Frame("final")
                                 .str("id", "file")
                                 .integer("t0", 0)
                                 .integer("t1", static_cast<long long>(audio_ms))
                                 .str("text", r.text)
                                 .str("languageRoute", c.engine.language)
                                 .boolean("isFinal", true)
                                 .real("durationMs", r.total_ms, 1)
                                 .real("rtf", audio_ms > 0 ? r.total_ms / audio_ms : 0.0, 4)
                                 .str("backend", engine.backend)
                                 .real("loadMs", engine.load_ms, 1));
    return tp2::kExitOk;
}

int run(const std::vector<std::string> & argv) {
    install_handlers();
    tp2::Command c;
    std::string error;
    if (!tp2::parse_command(argv, c, error)) return fatal("invalid_arguments", error);
    tp2::LogLevel level = tp2::LogLevel::Warn;
    tp2::parse_log_level(c.log_level, level);
    Emitter::instance().set_log_level(level);

    if (c.name == "version") {
        // Exact template version contract (no kind/seq envelope).
        const std::string line = "{\"protocol\":1,\"version\":\"" + std::string(kVersion) + "\"}\n";
        std::fwrite(line.data(), 1, line.size(), stdout);
        return std::fflush(stdout) == 0 ? tp2::kExitOk : tp2::kExitRuntime;
    }
    if (c.name == "help") {
        std::fputs(tp2::usage_text(), stdout);
        return std::fflush(stdout) == 0 ? tp2::kExitOk : tp2::kExitRuntime;
    }
    if (c.name == "devices") return run_devices();
    if (c.name == "permission") return run_permission(c);
    tp2::install_engine_log_sink();
    if (c.name == "check") return run_check(c);
    if (c.name == "transcribe") return run_transcribe(c);
    return tp2::run_serve(c, std::string(kVersion));
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t * wargv[]) {
    std::vector<std::string> argv;
    argv.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        if (n <= 0) {
            _setmode(_fileno(stdout), _O_BINARY);
            return fatal("invalid_arguments", "argument " + std::to_string(i) + " is not valid UTF-16");
        }
        std::string s(static_cast<std::size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wargv[i], -1, s.data(), n, nullptr, nullptr);
        s.pop_back();
        argv.push_back(std::move(s));
    }
    return run(argv);
}
#else
int main(int argc, char * argv[]) { return run(std::vector<std::string>(argv, argv + argc)); }
#endif
