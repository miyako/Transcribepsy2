// Loads and validates one Parakeet engine/model for a CLI command.
#pragma once

#include "options.h"

#include <memory>
#include <string>

namespace parakeet {
class Engine;
}

namespace tp2 {

struct LoadedEngine {
    std::unique_ptr<parakeet::Engine> engine;
    std::string model_type;      // e.g. "tdt"
    std::string model_variant;   // GGUF parakeet.model_variant (may be empty)
    std::string backend;         // effective backend name reported by the engine
    std::string device_name;     // fit-check device
    bool backend_fallback = false;
    std::string fallback_reason; // why a compiled GPU backend was not used (auto)
    bool fits = true;
    std::string fit_reason;
    unsigned long long required_bytes = 0;
    unsigned long long free_bytes = 0;
    double load_ms = 0;
};

// Validates the model file and backend, runs the memory-fit projection for
// `audio_seconds`, then constructs the engine. On failure returns false with
// an error code (protocol.cpp exit_code_for) and a message naming the input.
bool load_engine(const EngineSettings & settings, float audio_seconds, LoadedEngine & out, std::string & code,
                 std::string & message);

// Routes ggml/engine logs to stderr diagnostics.
void install_engine_log_sink();

// Pre-encoded JSON array of compiled ggml backend registry names.
std::string compiled_backends_json();

}  // namespace tp2
