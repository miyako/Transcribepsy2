// The `serve` command: one long-lived transcription session (docs/protocol.md).
#pragma once

#include "options.h"

#include <atomic>
#include <string>

namespace tp2 {

// Set by SIGINT/SIGTERM (or the Windows console control handler).
extern std::atomic<bool> g_signal_stop;

int run_serve(const Command & command, const std::string & version);

}  // namespace tp2
