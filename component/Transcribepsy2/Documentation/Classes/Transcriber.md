# Transcriber

`cs.TranscribePsy2.Transcriber` runs QVAC TranscribePsy2 speech-to-text through
the bundled `transcribepsy2-cli`. Inside the component the class is `cs.Transcriber`.

```4d
var $t : cs.TranscribePsy2.Transcriber
$t:=cs.TranscribePsy2.Transcriber.new("macOS-universal")  // "Windows-x64" on Windows
```

`new($target)` selects `Resources/bin/macOS/transcribepsy2-cli` (universal
arm64 + x86_64) or `Resources/bin/Windows/transcribepsy2-cli.exe`. Windows
requires the explicit `"Windows-x64"` target; anything else fails with
`unsupported_architecture` when a method runs. The executable is never searched
on `PATH`.

## One-shot methods

All return `{ok; stdout; stderr; exitCode; value}` on success and
`{ok:false; error:{code; message}}` on failure. A CLI failure keeps the process
streams and `exitCode` and reports the CLI's own error `code` and `message`
(the process-level error is kept in `error.process`). Validation failures in 4D
happen before launch and have no `exitCode`. Leading `warning` frames (for
example `backend_fallback`) are returned in `warnings`.

| Method | Result `value` | Timeout |
| --- | --- | --- |
| `version()` | `{"protocol":1,"version":"21.0.0"}` | 30 s |
| `devices()` | `{kind:"devices"; devices:[{id; name; kind:"capture"; isDefault}]}` | 30 s |
| `permission($request : Boolean)` | `{kind:"permission"; microphone; requested; requestSupported}` | 30 s, 130 s with `$request` |
| `check($options)` | `{kind:"check"; modelType; modelVariant; backend; fits; requiredBytes; freeBytes; loadMs; strategies; compiledBackends; …}` | `$options.timeout` or 120 s |
| `transcribeFile($audio; $options)` | `{kind:"final"; id:"file"; t0; t1; text; durationMs; rtf; backend; loadMs}` | `$options.timeout` or 600 s |

`microphone` is `authorized`, `denied`, `restricted`, `notDetermined` or
`unknown`. On macOS `permission(True)` shows the consent prompt, attributed to
the host application; Windows has no per-app prompt (`requestSupported:false`).

`check` and `transcribeFile` accept `model` (required), `backend`, `language`,
`threads`, `logLevel` and `timeout`; `check` also `requireFit`, `transcribeFile`
also `prewarm`. `$audio` is a WAV, FLAC or MP3 file (any rate and channel
count; it is mixed and resampled to 16 kHz mono).

## Sessions

```4d
$state:=$t.start($options; $events)
```

Validates `$options` and `$events`, launches `transcribepsy2-cli serve` in
worker `TranscribePsy2.<epoch>` and returns the shared session state at once.
Invalid input returns a separate state with `status:"failed"`,
`finished:true` and `error.code` `invalid_option`, `model_not_found`,
`file_open_failed` or `already_running` (a second `start()` on an instance whose
session is still active). Nothing is coerced silently.

### Options

Paths are Text (POSIX on macOS, platform path on Windows) or `4D.File`.

| Option | CLI flag | Type | Default |
| --- | --- | --- | --- |
| `model` | `--model` | path, must exist | required |
| `source` | `--source` | `"mic"`, `"stdin"` or `"file"` | `"mic"` |
| `device` | `--device` | `"default"` or an id from `devices()` (mic only) | `"default"` |
| `file`, `filePace` | `--file`, `--file-pace` | path; `"realtime"` or `"fast"` (file only) | `"realtime"` |
| `pcmFormat` | `--pcm-format` | `"s16le"` or `"f32le"`, 16 kHz mono (stdin only) | `"s16le"` |
| `language` | `--language` | `"auto"`, `"en"` or `"other"` (TranscribePsy EU routing) | `"auto"` |
| `backend` | `--backend` | `"auto"`, `"cpu"`, `"metal"` (macOS), `"vulkan"`/`"cuda"` (Windows, if built) | `"auto"` |
| `threads` | `--threads` | integer 0–256, 0 = engine default | 0 |
| `vad` | `--vad` | `"energy"` | `"energy"` |
| `vadThresholdDb`, `vadMarginDb` | `--vad-threshold-db`, `--vad-margin-db` | number | -45, 10 |
| `vadHangoverMs`, `vadPreRollMs` | `--vad-hangover-ms`, `--vad-pre-roll-ms` | integer | 600, 300 |
| `minUtteranceMs`, `maxUtteranceMs` | `--min-utterance-ms`, `--max-utterance-ms` | integer | 200, 20000 |
| `partialIntervalMs` | `--partial-interval-ms` | integer, 0 disables partials | 700 |
| `maxQueueMs`, `statsIntervalMs` | `--max-queue-ms`, `--stats-interval-ms` | integer | 30000, 5000 |
| `logLevel` | `--log-level` | `"error"`, `"warn"`, `"info"`, `"debug"` | `"warn"` |
| `prewarm`, `requireFit` | `--no-prewarm`, `--require-fit` | Boolean | True, False |
| `stopTimeout` | (component) | seconds 1–3600 before `stop()` turns into termination | 30 |

Types are checked in 4D. Ranges are checked by the CLI, which reports the
offending flag and value in a fatal `error` event (for example
`--threads must be an integer from 0 to 256, got "999"`).

### Events

`$events` may contain `onReady`, `onStatus`, `onSpeech`, `onPartial`, `onFinal`,
`onStats`, `onWarning`, `onError` and `onStopped`, each a `Formula`. They run in
order on worker `TranscribePsy2.callbacks.<epoch>` and receive a copy of the
protocol frame (see [protocol](../../../../docs/protocol.md)); `onStatus` frames
also carry the component `status`. After the process exits, a last `onStatus`
arrives with `state:"finished"`, the final `status`, `exitCode` and `error`.

A slow callback never blocks protocol parsing. When more than 256 callbacks are
pending, further `partial` and `stats` callbacks are dropped and counted in
`droppedCallbacks`; finals, errors and status changes are always delivered.
An error raised by host code in a callback is handled by the host's own error
handling (in an interpreted host it can open the error dialog); the component
counts it in `callbackErrors` and keeps the session running. Do not touch
form objects directly from a callback; use `CALL FORM`.

### State

The shared object returned by `start()` (and copied by `getStatus()`):

| Property | Meaning |
| --- | --- |
| `status` | `starting` → `running` (after `ready`) ⇄ `paused` → `stopping` → `stopped`, or `failed` / `terminated` |
| `cliState`, `ready` | last CLI status state; the `ready` frame (strategy, backend, effective settings) |
| `epoch`, `session` | generation token; also passed to the CLI as `--session` |
| `error` | `Null` or `{code; message}` |
| `backend`, `source` | effective backend, input source |
| `utteranceCount`, `transcript` | finals received; their non-empty texts joined by spaces |
| `partial`, `partialId` | latest partial hypothesis and its utterance id |
| `stats`, `stopped`, `lastWarning` | latest `stats`, the `stopped` frame, latest `warning` |
| `warningCount`, `errorCount` | counts of `warning` and `error` frames |
| `pendingCallbacks`, `droppedCallbacks`, `callbackErrors`, `lastCallbackError` | callback delivery |
| `exitCode`, `stderr`, `finished` | process exit code (Null when terminated), stderr tail (16 KiB), end of session |

### Control

| Method | Contract |
| --- | --- |
| `stop($wait : Real)` | Graceful stop: sends `{"cmd":"stop"}` and closes stdin; the CLI flushes the open utterance, emits its final and `stopped`, exits 0. Terminated after `stopTimeout`. `$wait` > 0 blocks the caller up to `$wait` seconds. Returns `getStatus()`. |
| `flush()` | Finalize the current utterance without stopping. |
| `pause()` / `resume()` | Pause: the open utterance is finalized; captured audio is discarded (counted in `pausedSamples`) and the timeline keeps advancing. |
| `feed($pcm : 4D.Blob)` | `source:"stdin"` only: raw PCM in `pcmFormat`. In this mode stdin carries audio only, so `pause`/`resume`/`flush` are ignored and `stop()` ends the stream (EOF). |
| `terminate($wait : Real)` | Immediate termination, no final guarantee. On an instance without an active session (for example a fresh instance in `On Exit`) it terminates every session of the component. Waits up to `$wait` s (default 5); returns `{ok; requested; remaining}`. |
| `isRunning()` | True until the session has finished. |
| `getStatus()`, `getStats()` | Copy of the state; latest `stats` frame (also requests a fresh one). |
| `getTranscript()`, `clearTranscript()` | Accumulated final text. |

Every control message is bound to the session epoch: calls on an instance
whose session has finished do nothing, and a stale message can never reach a
newer session. Sessions are not restarted automatically.
