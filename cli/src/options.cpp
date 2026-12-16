#include "options.h"

#include "json.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

namespace tp2 {

namespace {

const std::set<std::string> kEngineOptions = {"--model", "--backend", "--language", "--threads", "--log-level"};
const std::set<std::string> kServeOptions = {
    "--source", "--device", "--file", "--file-pace", "--pcm-format", "--session", "--max-queue-ms",
    "--stats-interval-ms", "--vad", "--vad-threshold-db", "--vad-margin-db", "--vad-hangover-ms",
    "--vad-pre-roll-ms", "--min-utterance-ms", "--max-utterance-ms", "--partial-interval-ms"};

std::string quoted(const std::string & value) { return json_string(value); }

bool parse_int(const std::string & name, const std::string & text, long lo, long hi, int & out,
               std::string & error) {
    char * end = nullptr;
    errno = 0;
    const long v = std::strtol(text.c_str(), &end, 10);
    if (text.empty() || *end != '\0' || errno == ERANGE || v < lo || v > hi) {
        error = name + " must be an integer from " + std::to_string(lo) + " to " + std::to_string(hi) +
                ", got " + quoted(text);
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parse_float(const std::string & name, const std::string & text, double lo, double hi, float & out,
                 std::string & error) {
    char * end = nullptr;
    errno = 0;
    const double v = std::strtod(text.c_str(), &end);
    if (text.empty() || *end != '\0' || errno == ERANGE || !std::isfinite(v) || v < lo || v > hi) {
        char range[96];
        std::snprintf(range, sizeof range, " must be a number from %g to %g, got ", lo, hi);
        error = name + range + quoted(text);
        return false;
    }
    out = static_cast<float>(v);
    return true;
}

bool one_of(const std::string & name, const std::string & value, const std::set<std::string> & allowed,
            std::string & error) {
    if (allowed.count(value)) return true;
    std::string list;
    for (const auto & a : allowed) list += (list.empty() ? "" : ", ") + a;
    error = name + " must be one of " + list + ", got " + quoted(value);
    return false;
}

bool valid_session(const std::string & s) {
    if (s.empty() || s.size() > 64) return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.')) return false;
    return true;
}

}  // namespace

bool parse_command(const std::vector<std::string> & argv, Command & out, std::string & error) {
    out = Command{};
    for (std::size_t i = 1; i < argv.size(); ++i) {
        if (!valid_utf8(argv[i])) {
            error = "argument " + std::to_string(i) + " is not valid UTF-8";
            return false;
        }
        if (argv[i].find('\0') != std::string::npos) {
            error = "argument " + std::to_string(i) + " contains NUL";
            return false;
        }
    }
    if (argv.size() < 2) {
        error = "a command is required; run --help";
        return false;
    }
    const std::string & first = argv[1];
    if (first == "--version" || first == "--help" || first == "help") {
        if (argv.size() != 2) {
            error = first + " takes no further arguments, got " + quoted(argv[2]);
            return false;
        }
        out.name = first == "--version" ? "version" : "help";
        return true;
    }
    static const std::set<std::string> commands = {"devices", "permission", "check", "transcribe", "serve"};
    if (!commands.count(first)) {
        error = "unknown command " + quoted(first) + "; expected --version, --help, devices, permission, check, "
                "transcribe or serve";
        return false;
    }
    out.name = first;

    std::set<std::string> allowed;
    std::set<std::string> flags;
    if (first == "permission") {
        flags = {"--request"};
    } else if (first == "check") {
        allowed = kEngineOptions;
        flags = {"--require-fit"};
    } else if (first == "transcribe") {
        allowed = kEngineOptions;
        allowed.insert("--wav");
        flags = {"--prewarm"};
    } else if (first == "serve") {
        allowed = kEngineOptions;
        allowed.insert(kServeOptions.begin(), kServeOptions.end());
        flags = {"--no-prewarm", "--require-fit"};
    }

    std::map<std::string, std::string> values;
    std::set<std::string> seen_flags;
    for (std::size_t i = 2; i < argv.size(); ++i) {
        const std::string & a = argv[i];
        if (flags.count(a)) {
            if (!seen_flags.insert(a).second) {
                error = "option " + a + " was given more than once";
                return false;
            }
            continue;
        }
        if (!allowed.count(a)) {
            error = "option " + quoted(a) + " is not valid for " + first;
            return false;
        }
        if (i + 1 >= argv.size()) {
            error = a + " requires a value";
            return false;
        }
        if (values.count(a)) {
            error = "option " + a + " was given more than once";
            return false;
        }
        values[a] = argv[++i];
    }
    auto get = [&](const char * k) -> const std::string * {
        auto it = values.find(k);
        return it == values.end() ? nullptr : &it->second;
    };

    out.request = seen_flags.count("--request") > 0;
    if (const auto * v = get("--log-level")) {
        if (!one_of("--log-level", *v, {"error", "warn", "info", "debug"}, error)) return false;
        out.log_level = *v;
    }

    if (first == "check" || first == "transcribe" || first == "serve") {
        const auto * model = get("--model");
        if (!model || model->empty()) {
            error = first + " requires --model <path to a TranscribePsy2 GGUF>";
            return false;
        }
        out.engine.model = *model;
        if (const auto * v = get("--backend")) {
#if defined(__APPLE__)
            if (!one_of("--backend", *v, {"auto", "cpu", "metal"}, error)) return false;
#elif defined(_WIN32)
            if (!one_of("--backend", *v, {"auto", "cpu", "vulkan", "cuda"}, error)) return false;
#else
            if (!one_of("--backend", *v, {"auto", "cpu", "vulkan", "cuda"}, error)) return false;
#endif
            out.engine.backend = *v;
        }
        if (const auto * v = get("--language")) {
            if (!one_of("--language", *v, {"auto", "en", "other"}, error)) return false;
            out.engine.language = *v;
        }
        if (const auto * v = get("--threads"))
            if (!parse_int("--threads", *v, 0, 256, out.engine.threads, error)) return false;
        out.engine.require_fit = seen_flags.count("--require-fit") > 0;
        out.engine.prewarm = first == "serve" ? seen_flags.count("--no-prewarm") == 0
                                              : seen_flags.count("--prewarm") > 0;
    }

    if (first == "transcribe") {
        const auto * wav = get("--wav");
        if (!wav || wav->empty()) {
            error = "transcribe requires --wav <path to an audio file>";
            return false;
        }
        out.wav = *wav;
    }

    if (first == "serve") {
        auto & s = out.serve;
        if (const auto * v = get("--source")) {
            if (!one_of("--source", *v, {"mic", "stdin", "file"}, error)) return false;
            s.source = *v;
        }
        if (const auto * v = get("--device")) {
            if (v->empty()) {
                error = "--device must be \"default\" or an id returned by devices, got \"\"";
                return false;
            }
            s.device = *v;
        }
        if (const auto * v = get("--file")) s.file = *v;
        if (s.source == "file" && s.file.empty()) {
            error = "--source file requires --file <path>";
            return false;
        }
        if (s.source != "file" && get("--file")) {
            error = "--file is only valid with --source file, got --source " + quoted(s.source);
            return false;
        }
        if (s.source != "mic" && get("--device")) {
            error = "--device is only valid with --source mic, got --source " + quoted(s.source);
            return false;
        }
        if (const auto * v = get("--file-pace")) {
            if (!one_of("--file-pace", *v, {"realtime", "fast"}, error)) return false;
            s.file_pace = *v;
        }
        if (const auto * v = get("--pcm-format")) {
            if (!one_of("--pcm-format", *v, {"s16le", "f32le"}, error)) return false;
            if (s.source != "stdin") {
                error = "--pcm-format is only valid with --source stdin, got --source " + quoted(s.source);
                return false;
            }
            s.pcm_format = *v;
        }
        if (const auto * v = get("--session")) {
            if (!valid_session(*v)) {
                error = "--session must be 1-64 characters of A-Z a-z 0-9 . _ -, got " + quoted(*v);
                return false;
            }
            s.session = *v;
        }
        if (const auto * v = get("--vad"))
            if (!one_of("--vad", *v, {"energy"}, error)) return false;
        if (const auto * v = get("--max-queue-ms"))
            if (!parse_int("--max-queue-ms", *v, 1000, 600000, s.max_queue_ms, error)) return false;
        if (const auto * v = get("--stats-interval-ms"))
            if (!parse_int("--stats-interval-ms", *v, 0, 3600000, s.stats_interval_ms, error)) return false;
        auto & vad = s.vad;
        if (const auto * v = get("--vad-threshold-db"))
            if (!parse_float("--vad-threshold-db", *v, -90, 0, vad.threshold_db, error)) return false;
        if (const auto * v = get("--vad-margin-db"))
            if (!parse_float("--vad-margin-db", *v, 0, 40, vad.margin_db, error)) return false;
        if (const auto * v = get("--vad-hangover-ms"))
            if (!parse_int("--vad-hangover-ms", *v, 100, 5000, vad.silence_ms, error)) return false;
        if (const auto * v = get("--vad-pre-roll-ms"))
            if (!parse_int("--vad-pre-roll-ms", *v, 0, 2000, vad.pre_roll_ms, error)) return false;
        if (const auto * v = get("--min-utterance-ms"))
            if (!parse_int("--min-utterance-ms", *v, 20, 5000, vad.min_speech_ms, error)) return false;
        if (const auto * v = get("--max-utterance-ms"))
            if (!parse_int("--max-utterance-ms", *v, 2000, 60000, vad.max_utterance_ms, error)) return false;
        if (const auto * v = get("--partial-interval-ms"))
            if (!parse_int("--partial-interval-ms", *v, 0, 60000, vad.partial_ms, error)) return false;
        if (vad.partial_ms != 0 && vad.partial_ms < 100) {
            error = "--partial-interval-ms must be 0 (disabled) or at least 100, got " +
                    quoted(std::to_string(vad.partial_ms));
            return false;
        }
        if (vad.min_speech_ms >= vad.max_utterance_ms) {
            error = "--min-utterance-ms (" + std::to_string(vad.min_speech_ms) +
                    ") must be less than --max-utterance-ms (" + std::to_string(vad.max_utterance_ms) + ")";
            return false;
        }
        if (s.max_queue_ms < vad.max_utterance_ms) {
            error = "--max-queue-ms (" + std::to_string(s.max_queue_ms) +
                    ") must be at least --max-utterance-ms (" + std::to_string(vad.max_utterance_ms) + ")";
            return false;
        }
    }
    return true;
}

const char * usage_text() {
    return "transcribepsy2-cli: QVAC TranscribePsy2 transcription for the TranscribePsy2 4D component\n"
           "\n"
           "usage:\n"
           "  transcribepsy2-cli --version\n"
           "  transcribepsy2-cli --help\n"
           "  transcribepsy2-cli devices\n"
           "  transcribepsy2-cli permission [--request]\n"
           "  transcribepsy2-cli check --model <gguf> [engine options] [--require-fit]\n"
           "  transcribepsy2-cli transcribe --model <gguf> --wav <audio> [engine options] [--prewarm]\n"
           "  transcribepsy2-cli serve --model <gguf> [engine options] [serve options]\n"
           "\n"
           "engine options:\n"
           "  --backend auto|cpu|metal|vulkan|cuda   (platform-dependent; default auto)\n"
           "  --language auto|en|other               TranscribePsy EU routing (default auto)\n"
           "  --threads <0-256>                      0 = engine default\n"
           "  --log-level error|warn|info|debug      stderr verbosity (default warn)\n"
           "\n"
           "serve options:\n"
           "  --source mic|stdin|file                (default mic)\n"
           "  --device default|<id from devices>     --source mic only\n"
           "  --file <audio> --file-pace realtime|fast\n"
           "  --pcm-format s16le|f32le               --source stdin only (16 kHz mono)\n"
           "  --session <id>                         echoed in every frame\n"
           "  --vad energy --vad-threshold-db <dB> --vad-margin-db <dB>\n"
           "  --vad-hangover-ms <ms> --vad-pre-roll-ms <ms>\n"
           "  --min-utterance-ms <ms> --max-utterance-ms <ms> --partial-interval-ms <ms|0>\n"
           "  --max-queue-ms <ms> --stats-interval-ms <ms|0> --no-prewarm --require-fit\n"
           "\n"
           "stdout carries NDJSON protocol frames only; stderr carries diagnostics.\n"
           "exit codes: 0 ok, 2 arguments, 3 model, 4 audio, 5 runtime.\n";
}

}  // namespace tp2
