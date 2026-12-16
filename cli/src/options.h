// Command-line parsing and validation. Every rejection names the offending
// option and value so the 4D side can diagnose it (docs/cli.md).
#pragma once

#include "segmenter.h"

#include <string>
#include <vector>

namespace tp2 {

struct EngineSettings {
    std::string model;            // UTF-8 path
    std::string backend = "auto"; // auto | cpu | metal | vulkan | cuda
    std::string language = "auto";// auto | en | other (TranscribePsy EU routing)
    int threads = 0;              // 0 = engine default
    bool prewarm = true;
    bool require_fit = false;     // fail instead of warn when the memory fit check fails
};

struct ServeSettings {
    std::string source = "mic";   // mic | stdin | file
    std::string device = "default";
    std::string file;             // --source file
    std::string file_pace = "realtime";  // realtime | fast
    std::string pcm_format = "s16le";    // --source stdin: s16le | f32le
    std::string session;          // empty = generated
    int max_queue_ms = 30000;
    int stats_interval_ms = 5000; // 0 = only on request
    SegmenterOptions vad;
};

struct Command {
    std::string name;             // version | help | devices | permission | check | transcribe | serve
    bool request = false;         // permission --request
    std::string wav;              // transcribe --wav
    std::string log_level = "warn";
    EngineSettings engine;
    ServeSettings serve;
};

// Returns false with a message naming the option/value on failure.
bool parse_command(const std::vector<std::string> & argv, Command & out, std::string & error);

const char * usage_text();

}  // namespace tp2
