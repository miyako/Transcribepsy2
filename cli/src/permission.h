// Microphone authorization (docs/audio.md).
//
// macOS: TCC attributes a CLI's microphone access to its *responsible
// process*. When 4D launches the CLI through SystemWorker, that is the 4D
// application (or the merged host app), so the prompt shows the host's name
// and its NSMicrophoneUsageDescription. A hardened-runtime signed CLI also
// needs the com.apple.security.device.audio-input entitlement.
//
// Windows: Settings > Privacy & security > Microphone. Unpackaged desktop apps
// have no per-app consent prompt; the CLI reads the consent store registry
// values to report the global switches.
#pragma once

#include <string>

namespace tp2 {

// "authorized" | "denied" | "restricted" | "notDetermined" | "unknown"
std::string microphone_authorization();
// Whether request_microphone_access() can show a prompt on this platform.
bool microphone_request_supported();
// Blocks until the user answers (macOS, bounded at 120 s); returns the status.
std::string request_microphone_access();

}  // namespace tp2
