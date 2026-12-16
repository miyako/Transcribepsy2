# TranscribePsy2 --- 4D Component

## Developer implementation specification

**Target:** 4D component for Windows x64 and macOS Universal (arm64 +
x86_64)\
**Runtime:** C++17 CLI backed by `qvac-fabric-speech.cpp` / Parakeet\
**Public feature:** continuous, real-time transcription sessions exposed
to 4D through `4D.SystemWorker`\
**Document status:** consolidated implementation specification based on
the supplied GPT, Mistral, Gemini and Grok proposals, `meta.md`, and the
included `transcribepsy2` prototype archive.

------------------------------------------------------------------------

## 1. Purpose and product requirements

Build a production-quality 4D component that makes QVAC TranscribePsy2
available to 4D applications on:

-   macOS Universal: one executable containing `arm64` and `x86_64`
    slices.
-   Windows x64: native x64 executable.
-   No Windows ARM64 support is promised in v1.

The component must prioritize long-lived, continuous transcription
rather than one-process-per-request execution. It must expose a small,
stable 4D API while a bundled native CLI owns model loading, audio
acquisition, audio normalization, segmentation/streaming, inference and
transcript event generation.

The CLI is a first-class operational interface. It must accept all fixed
startup configuration as command-line arguments, remain alive during a
session, emit machine-readable events continuously on stdout, and write
diagnostics only to stderr. The 4D component must not need to poll
files, run a local HTTP server, or open a TCP port.

### 1.1 Non-goals for v1

-   Do not bundle model weights in the component ZIP.
-   Do not introduce Python, PyTorch, NeMo, ONNX Runtime, a browser UI,
    HTTP server, or TCP IPC.
-   Do not implement a component-over-private-plug-in hybrid.
-   Do not promise Japanese or general multilingual recognition.
    Published TranscribePsy2 language coverage is
    European-language-only.
-   Do not describe utterance/rolling-window output as equivalent to
    cache-aware token-by-token streaming.
-   Do not silently discard audio, silently switch an explicitly
    requested backend, or silently fall back from a requested model
    capability.

## 2. Consolidated technical findings and critical caveats

### 2.1 Models

The supplied research identifies two GGUF model families:

  ------------------------------------------------------------------------------------
  Model                           Approx. parameters Published        Quantized GGUF
                                                     languages        sizes
  ---------------------------- --------------------- ---------------- ----------------
  TranscribePsy2-0.6B                           627M 25 European      Q8_0 715 MiB; Q5
                                                     languages        492 MiB; Q4 411
                                                                      MiB

  TranscribePsy2-250M-EU-sub                    254M Dutch, English,  Q8_0 291 MiB; Q5
                                                     French, German,  211 MiB; Q4 180
                                                     Italian, Polish, MiB
                                                     Portuguese,      
                                                     Spanish          
  ------------------------------------------------------------------------------------

The 0.6B model supports verbatim transcription and an optional clean
mode in the published model description. The 250M model is the smaller
verbatim-oriented option. Clean mode must be off by default and must
only be exposed if the exact GGUF + engine build is verified to support
it.

**Model distribution:** weights are downloaded or installed separately.
The component accepts a model file path and validates it. If a
model-download helper is added later, it must use official repositories,
pinned artifact metadata and SHA-256 verification; downloading is not
required for the first usable release.

**Recommended development model:** begin with 250M Q8_0 or Q5 for faster
iteration and lower memory requirements. Benchmark 0.6B Q8_0 for
accuracy. Do not hard-code a default model until both have been measured
on representative target machines.

### 2.2 Streaming distinction --- the most important design constraint

The supplied sources are not fully consistent about what "streaming"
means:

1.  The TranscribePsy2 announcement describes the released model as
    batch/complete-utterance transcription rather than native streaming.
2.  The Parakeet engine documentation cited in the proposals describes
    streaming APIs for the TranscribePsy EU family, including
    `Engine::stream_start()`, arbitrary PCM feed calls and `finalize()`.
3.  The proposals caution that API streaming support does not prove that
    every TranscribePsy2 GGUF, especially the 250M EU-sub model,
    supports that same streaming route.
4.  The included prototype implements an alternative VAD segmenter that
    repeatedly decodes the growing utterance to produce provisional
    hypotheses, then commits a final transcript.

**Required engineering rule:** do not assume native streaming
compatibility from the model family name. Before enabling native
streaming for a model, prove that the exact pinned engine revision loads
the exact GGUF and that its streaming session produces correct, stable
results. Record this in a model-capability table and tests.

### 2.3 Required streaming implementation strategy

Implement a model-independent transcription-session interface with two
possible execution strategies:

**Strategy A --- native engine streaming (preferred only after
verified):** - Use the Parakeet engine streaming API directly from the
C++ CLI. - Feed arbitrary PCM blocks using the verified `feed_pcm_f32` /
`feed_pcm_i16` API. - Call `finalize()` on flush or graceful stop; call
`cancel()` only for immediate cancellation. - Respect the effective
chunk size, lookahead, language routing and model-specific constraints
returned by the pinned engine. - Do not claim this path is available for
a model until the compatibility test passes.

**Strategy B --- VAD utterance adapter (mandatory fallback):** - Capture
continuously and segment speech into bounded utterances using
VAD/end-of-utterance detection. - Run ordinary complete-utterance
inference on each closed utterance. - Emit a final event as soon as
inference completes. - Optionally re-decode the currently open utterance
every configured interval to emit provisional `partial` hypotheses, if
benchmarks show that the added work is sustainable. - Partials replace
prior partials for the same utterance; a final commits the utterance. -
Never manufacture partials by splitting a final transcript into words.

The public 4D API and event contract must be identical whichever
strategy is active. The `ready` event must disclose the actual strategy
and effective latency settings. This allows a later engine/model update
without changing the 4D-facing API.

**Latency honesty:** native rolling-window streaming may have chunk +
right-lookahead latency; automatic language routing may buffer initial
audio (the proposals cite up to 20 seconds for an auto route in one
engine path). VAD utterance mode waits for an utterance boundary before
final output. Explicit language selection may reduce routing delay where
supported. Report measured latency and effective configuration; do not
promise a universal "instant" or word-level latency.

## 3. Architecture

``` text
4D host application
  |
  +-- cs.TranscribePsy2.Transcriber (public facade)
        |
        +-- CALL WORKER / dedicated session worker
              |
              +-- 4D.SystemWorker (long-lived child process)
                    |-- stdin: control commands (and optionally raw PCM)
                    |-- stdout: versioned NDJSON protocol
                    |-- stderr: diagnostics only
                    |
                    +-- Resources/bin/macOS/transcribepsy2-cli
                    |      Universal arm64 + x86_64
                    |
                    +-- Resources/bin/Windows/transcribepsy2-cli.exe
                           x64
                              |
                              +-- audio source / capture
                              +-- resample + mono mix to 16 kHz
                              +-- bounded audio buffers
                              +-- VAD / EOU or verified engine streaming
                              +-- one loaded Parakeet engine/model
                              +-- inference worker
                              +-- NDJSON event writer
```

Use the CLI-backed component architecture from
`miyako/4d-component-template`; use the long-lived process and event
lifecycle pattern from `miyako/dashboard`.

-   One CLI process and one loaded engine/model per transcription
    session.
-   One `4D.SystemWorker` per session.
-   One active session per `Transcriber` instance in v1. Multiple
    independent `Transcriber` instances may run separate sessions,
    subject to memory-fit checks.
-   Keep generic process/resource/quoting code separate from
    transcription-domain code.
-   Do not use TCP or HTTP.
-   Do not resolve executables through `PATH`; resolve only from
    component `Resources/bin`.
-   Do not use shell command wrappers such as `cmd /c`, `bash -c` or
    `sh -c`.

### 3.1 C++ implementation

Use C++17 and CMake. Link the Parakeet engine and ggml directly into the
CLI where practical. A thin wrapper around an upstream CLI may be useful
for an early experiment, but is not the production architecture: it
complicates lifecycle control, can reload models per utterance, and
weakens control over the event protocol.

Pin `qvac-fabric-speech.cpp` to an immutable commit. Do not build from a
floating `master` branch. Pin the associated ggml/dependency versions
using the repository's supported build or vcpkg mechanism. Enable only
the Parakeet/TranscribePsy2 dependencies and platform backends required
for the product.

The exact upstream CMake option names and API signatures must be taken
from the pinned checkout. Do not copy unverified flags or API calls from
this document.

## 4. Native CLI specification

### 4.1 Executable names and commands

Use a consistent executable basename:

-   macOS: `transcribepsy2-cli`
-   Windows: `transcribepsy2-cli.exe`

Required commands:

``` text
transcribepsy2-cli --version
transcribepsy2-cli --help
transcribepsy2-cli devices
transcribepsy2-cli permission [--request]
transcribepsy2-cli check --model <path> [model/runtime options]
transcribepsy2-cli transcribe --model <path> --wav <path> [options]
transcribepsy2-cli serve --model <path> [options]
```

`serve` is the primary live-session command. It loads the model once,
initializes the selected audio source and processing pipeline, emits
`ready`, and continues until a stop command, stdin EOF or supported
termination signal.

Example:

``` text
transcribepsy2-cli serve
  --model "/absolute/path/to/transcribepsy2-250m-eu-sub-q8_0.gguf"
  --language auto
  --backend auto
  --device default
  --source mic
  --threads 0
  --vad energy
  --vad-threshold-db -45
  --vad-hangover-ms 600
  --min-utterance-ms 200
  --max-utterance-ms 20000
  --partial-interval-ms 700
```

The line breaks above are illustrative. The process launcher must pass
each argument as a separately quoted argument according to the
template's process contract.

### 4.2 Supported input sources

V1 should support:

-   `--source mic`: CLI owns microphone capture. This is the default
    component experience.
-   `--source stdin`: CLI reads raw PCM from stdin. This supports
    host-provided audio and future integrations.
-   `transcribe --wav`: deterministic offline path for testing and file
    transcription.

The included prototype also sketches file playback and loopback sources.
Treat loopback as optional and platform-specific; do not block the core
microphone + stdin + WAV release on it.

For stdin audio, define a framing contract before implementation. Do not
mix arbitrary JSON control lines and unframed binary PCM on the same
stream without an unambiguous framing scheme. A safe initial approach is
a dedicated raw-PCM mode where stdin is audio-only and lifecycle is
controlled by EOF/signals, or a length-prefixed binary frame protocol.
If JSON control commands are used, keep them on a separate channel or
use an explicitly framed multiplexed protocol.

### 4.3 Audio contract

Normalize all captured audio before inference:

  -----------------------------------------------------------------------
  Property                            Internal format
  ----------------------------------- -----------------------------------
  Sample rate                         16,000 Hz

  Channels                            1 (mono)

  Sample type                         float32 internally

  Optional stdin wire format          signed 16-bit little-endian PCM or
                                      float32, explicitly selected

  Timing                              session-relative sample clock
  -----------------------------------------------------------------------

Capture devices may use other rates and channel layouts. The CLI
performs channel mixing and resampling. 4D must not be responsible for
resampling microphone audio.

### 4.4 Startup validation

Before emitting `ready`, validate:

-   Required model path exists and is a regular file.
-   Model format and architecture are supported by the pinned engine.
-   Requested language is valid for the selected model.
-   Requested backend is supported on this OS and available on this
    machine.
-   Requested audio device exists and can be opened.
-   VAD, timing, thread and chunk options are within documented ranges.
-   Memory-fit preflight succeeds or emits a clear warning/failure
    according to policy.
-   Required permissions are available.

Do not emit `ready` until the model is loaded and the input source is
initialized. A failure must produce a structured error and a nonzero
exit code.

### 4.5 CLI exit codes

Use one documented mapping consistently:

  -----------------------------------------------------------------------
                                 Exit code Meaning
  ---------------------------------------- ------------------------------
                                         0 Normal completion / requested
                                           stop

                                         2 Invalid arguments or
                                           configuration

                                         3 Model load or model
                                           compatibility failure

                                         4 Audio device / permission /
                                           capture failure

                                         5 Runtime inference or protocol
                                           failure

                                       130 Interrupted by signal after
                                           graceful finalization, if
                                           signal semantics require a
                                           distinct code
  -----------------------------------------------------------------------

The exact numeric mapping may be adjusted to match the template's
established CLI contract, but it must be stable, documented and tested.
Do not mix competing exit-code conventions from proposal drafts.

## 5. NDJSON protocol (stdout) and diagnostics (stderr)

### 5.1 Framing rules

-   UTF-8.
-   One JSON object per line, terminated by LF (`\n`) on both platforms.
-   Flush stdout after every event.
-   stdout contains protocol frames only---no banners, debug logs,
    progress bars or raw transcript text.
-   stderr contains diagnostics only: startup logs, backend/model
    information, warnings, debug output and structured fatal errors if
    startup cannot reach protocol readiness.
-   Prefer emitting a structured `error` frame on stdout whenever the
    protocol is active, then exit with the documented code. Also write a
    diagnostic to stderr.
-   A non-empty stderr stream alone is not proof of failure; use
    protocol events and process exit status.
-   Enforce a maximum frame size of 256 KiB. Oversized output must be
    handled explicitly.
-   4D must parse arbitrary callback fragments: one `onData` callback
    may contain part of a line, one line, or many lines. Maintain a
    residual buffer until LF is received.
-   Reject malformed JSON, invalid UTF-8 and unsupported protocol
    versions without crashing the host.

### 5.2 Canonical event envelope

Use a single canonical field vocabulary throughout the implementation.
Recommended v1 envelope:

``` json
{
  "protocol": 1,
  "kind": "partial",
  "seq": 42,
  "session": "session-uuid",
  "timestamp": "2026-12-16T09:00:00+09:00"
}
```

`seq` is strictly increasing for every stdout event in a session. Audio
times are session-relative milliseconds or seconds; use milliseconds in
transcript payloads for precision and consistency.

### 5.3 Event types

**ready**

``` json
{"protocol":1,"kind":"ready","seq":1,"session":"...","version":"0.1.0","model":"...","language":"auto","backend":"metal","device":"default","sampleRate":16000,"channels":1,"strategy":"vad-utterance","effectiveChunkMs":0}
```

The `strategy` field must identify `native-stream` or `vad-utterance`.
`effectiveChunkMs` is meaningful for native streaming; use `null` or
omit it when not applicable. Include detected backend, device identity,
model identifier and relevant effective settings.

**status**

``` json
{"protocol":1,"kind":"status","seq":2,"state":"listening"}
```

Allowed states should include `starting`, `listening`, `paused`,
`processing`, `stopping`, `stopped`.

**speech**

``` json
{"protocol":1,"kind":"speech","seq":3,"state":"started","id":"utt-12","t0":1200}
```

Optional lifecycle signal for VAD onset/offset.

**partial**

``` json
{"protocol":1,"kind":"partial","seq":4,"id":"utt-12","t0":1200,"t1":3100,"text":"We need to review the","language":"en","isFinal":false}
```

A new partial with the same `id` replaces the previous partial for that
utterance.

**final**

``` json
{"protocol":1,"kind":"final","seq":5,"id":"utt-12","t0":1200,"t1":3600,"text":"We need to review the release.","language":"en","isFinal":true,"durationMs":420}
```

A final commits the utterance. Finals must never be discarded to catch
up with output consumers.

**stats**

``` json
{"protocol":1,"kind":"stats","seq":6,"audioSeconds":8.4,"processedSeconds":1.2,"queueDepth":0,"droppedSamples":0,"rtf":0.14}
```

Stats should be periodic or requested, not emitted at an excessive rate.

**warning**

``` json
{"protocol":1,"kind":"warning","seq":7,"code":"audio_overrun","message":"Audio backlog exceeded configured capacity"}
```

**error**

``` json
{"protocol":1,"kind":"error","seq":8,"code":"permission_denied","message":"Microphone access was denied","fatal":true}
```

**stopped**

``` json
{"protocol":1,"kind":"stopped","seq":9,"reason":"requested","audioSeconds":12.4,"wallSeconds":3.2}
```

### 5.4 Event semantics

-   `partial` replaces the previous partial for the same utterance ID.
-   `final` appends/commits the utterance and clears its partial state.
-   `seq` is strictly increasing.
-   `t0` and `t1` refer to the original captured audio timeline, not
    inference completion time.
-   `language` is the language actually used/detected for that
    utterance.
-   A final may arrive without a preceding partial.
-   On graceful stop, flush the open utterance, drain pending inference,
    emit all finals, then emit `stopped`.
-   On hard termination, no final guarantee is made.
-   Do not report a `final` twice for one utterance ID.
-   If a partial is unavailable in the selected inference strategy, emit
    no partial rather than fabricating one.

### 5.5 stdin control protocol

For microphone mode, stdin carries newline-delimited JSON control
commands:

``` json
{"cmd":"pause"}
{"cmd":"resume"}
{"cmd":"flush"}
{"cmd":"get_stats"}
{"cmd":"stop"}
```

Unknown commands return a nonfatal structured error and do not terminate
the process. Invalid JSON is reported as a protocol error.

-   `pause`: stop accepting/processing live input or pause capture
    according to a documented policy.
-   `resume`: resume capture.
-   `flush`: close and decode the current utterance / finalize the
    streaming tail without stopping.
-   `get_stats`: emit a stats frame.
-   `stop`: graceful stop; stop capture, flush tail, drain queue, emit
    `stopped`, exit.

EOF means graceful stop. A separate hard-kill path is provided by the 4D
component.

**Important:** raw PCM stdin mode must not use this JSON control channel
simultaneously unless the implementation defines explicit binary
framing. Prefer separate operating modes.

## 6. Audio capture, segmentation and inference

### 6.1 Platform capture

  ------------------------------------------------------------------------
  Platform                Capture API             Requirements
  ----------------------- ----------------------- ------------------------
  macOS                   AVAudioEngine /         Native device
                          CoreAudio               enumeration, capture,
                                                  sample-rate conversion

  Windows                 WASAPI shared mode      `IMMDeviceEnumerator`,
                                                  `IAudioClient`,
                                                  `IAudioCaptureClient`,
                                                  COM lifecycle
  ------------------------------------------------------------------------

The included prototype uses miniaudio as a cross-platform capture
abstraction with Core Audio on macOS and WASAPI on Windows. This is a
reasonable alternative to separate platform capture implementations if
it passes device, permission, format and long-run tests. Select one
capture approach and avoid maintaining two redundant capture stacks.

**Recommendation:** use miniaudio for the v1 capture abstraction if the
pinned revision and required platform behaviors are validated. Keep the
abstraction boundary clean so AVAudioEngine/WASAPI-native
implementations can replace it if permission/device behavior requires.

### 6.2 Buffering and threading

Use separate responsibilities:

1.  Capture callback/thread: copy samples quickly; never run inference
    here.
2.  Resampling/channel-mix stage: normalize to 16 kHz mono.
3.  Bounded audio ring buffer.
4.  VAD/segmenter.
5.  Bounded utterance or inference queue.
6.  Single inference worker per engine instance initially.
7.  Dedicated protocol writer with serialized sequence assignment.

The engine is not assumed to be safe for concurrent inference calls on
one instance. Serialize calls unless the pinned API explicitly
guarantees otherwise.

When a buffer or queue reaches capacity: - Never silently lose
samples. - Emit a warning/error with counts and timing. - Apply a
documented policy (pause capture, drop oldest buffered audio, or fail
the session); expose dropped sample counts. - Preserve timestamp
continuity and make gaps observable.

### 6.3 VAD / utterance segmentation

The included prototype provides a practical adaptive-energy segmenter
with 20 ms frames and these starting parameters:

  Parameter                             Prototype starting point
  ----------------------------------- --------------------------
  Absolute voice threshold                                -45 dB
  Margin over estimated noise floor                        10 dB
  Minimum speech to open utterance                        200 ms
  Silence hangover                                        600 ms
  Pre-roll                                                300 ms
  Maximum utterance                                    20,000 ms
  Partial re-decode interval                  700 ms; 0 disables

These are tuning starting points, not universal requirements. Keep all
values configurable and benchmark on quiet speech, noise, different
microphones and languages. If the engine's own VAD/EOU is available and
verified for the selected model, prefer it over a duplicate
implementation.

For a maximum-length cut, avoid cutting mid-word where possible. The
prototype proposes selecting a quiet point in the recent audio tail;
verify that this does not cause unacceptable omissions or duplicated
words.

### 6.4 Partial hypotheses in VAD mode

If partials are enabled, re-decode the current open utterance at
configured intervals. This may increase CPU/GPU use and can revise
previously emitted text. The host must treat them as replaceable
hypotheses, not committed transcript.

The final result is authoritative. Do not append partial strings to the
final transcript.

### 6.5 Inference and model lifecycle

-   Load the GGUF once per session.
-   Keep one engine/model instance alive for the session.
-   Do not start a new child process or reload the model for every
    utterance.
-   Implement one-shot WAV transcription early; it isolates model
    compatibility from microphone and 4D issues.
-   Record model load time, inference time, audio duration and RTF.
-   Expose clean mode only after verifying exact model support; default
    off.
-   Explicit language selection should be validated against the model's
    language allowlist.
-   `auto` is allowed only if the selected model/runtime supports it;
    disclose any startup buffering or routing delay.

## 7. 4D component API

### 7.1 Identity

Use the following consistent identity:

  Item                            Value
  ------------------------------- ---------------------------------
  Repository/component basename   `transcribepsy2`
  4D namespace                    `TranscribePsy2`
  Public class                    `cs.TranscribePsy2.Transcriber`
  CLI basename                    `transcribepsy2-cli`
  Component executable folder     `Resources/bin/{macOS,Windows}`

The repository, component, project, package and release ZIP names must
follow the template's basename rules. Namespace is independent.

### 7.2 Public API

Keep the public surface compact:

``` 4d
var $transcriber : cs.TranscribePsy2.Transcriber
$transcriber:=cs.TranscribePsy2.Transcriber.new("macOS-universal")

var $events : Object
$events:=New object
$events.onReady:=Formula(On_transcribe_ready($1))
$events.onPartial:=Formula(On_transcribe_partial($1))
$events.onFinal:=Formula(On_transcribe_final($1))
$events.onStatus:=Formula(On_transcribe_status($1))
$events.onError:=Formula(On_transcribe_error($1))

var $state : Object
$state:=$transcriber.start(
  New object(
    "model"; "/absolute/path/to/model.gguf";
    "language"; "auto";
    "backend"; "auto";
    "device"; "default";
    "source"; "mic"
  );
  $events
)
```

Required methods:

  ------------------------------------------------------------------------
  Method                               Contract
  ------------------------------------ -----------------------------------
  `new(target)`                        Resolve the platform-specific
                                       bundled CLI.

  `start(options; events)`             Validate, launch asynchronously,
                                       return initial session state
                                       immediately.

  `stop()`                             Graceful stop; flush and drain
                                       before exit.

  `terminate()`                        Immediate termination; safe to call
                                       from a fresh instance during host
                                       `On Exit`.

  `flush()`                            Finalize current utterance/tail
                                       without stopping session.

  `pause()` / `resume()`               Control live capture.

  `devices()`                          Return input device IDs, names,
                                       kinds and default status.

  `permission(request)`                Report microphone permission;
                                       optionally request it where
                                       supported.

  `version()`                          Return CLI version/protocol
                                       metadata.

  `transcribeFile(wavPath; options)`   Synchronous one-shot WAV path for
                                       deterministic use and tests.

  `isRunning()`                        Return current session state.

  `getStatus()` / `getStats()`         Return latest status and
                                       statistics.

  `getTranscript()` /                  Optional accumulated final
  `clearTranscript()`                  transcript convenience methods.
  ------------------------------------------------------------------------

Do not add model download management to the initial API unless there is
a concrete host requirement. Model acquisition and verification can be
documented separately.

### 7.3 Options

Required: - `model`: absolute path to a supported GGUF. - `source`:
`mic` or `stdin`; default `mic`. - `language`: `auto` or a
model-supported language code. - `backend`: `auto` or a
platform-supported explicit backend. - `device`: `default` or an ID
returned by `devices()`.

Optional: - `threads` - `cleanMode` (only if supported) - `vad` and VAD
thresholds/hangover/pre-roll/min/max utterance settings -
`partialIntervalMs` - `chunkMs` only for verified native streaming -
`coremlCacheDir` / Core ML enablement only after verified support -
`logLevel` - `maxQueueMs` / memory policy

Validate all options before launch. A duplicate `start()` on an active
instance fails explicitly. No silent coercion of invalid types or
unsupported settings.

### 7.4 Callback and worker rules

Use a dedicated cooperative worker for each active session, following
the dashboard lifecycle pattern. `SystemWorker` callbacks must be
serviced in a worker with an event loop. Keep slow host callback
execution from blocking stdout parsing; dispatch host callbacks through
a separate bounded callback queue/worker if required.

Callbacks receive immutable snapshots. Do not manipulate 4D UI objects
directly from a background worker. Use shared objects only where the 4D
worker model requires data to reach the original host owner.

Session state should include: - `status` - `epoch` / generation token -
`session` - `error` - `backend` - `input` - `utteranceCount` -
`transcript` - `finished` - latest stats and timestamps

Generation-bind all worker operations. A stale session handle must not
stop or mutate a replacement session.

### 7.5 Lifecycle

Normal start: 1. Validate arguments and model path in 4D. 2. Resolve CLI
from component Resources. 3. Launch `serve` with all fixed settings on
argv. 4. Parse stdout/stderr incrementally. 5. Transition to `running`
only after a valid `ready` frame and successful worker registration. 6.
Deliver events without blocking the parser.

Graceful stop: 1. Send `{"cmd":"stop"}`. 2. CLI stops capture. 3. Flush
open utterance / finalize engine tail. 4. Drain inference queue. 5. Emit
pending `final` events. 6. Emit `stopped`. 7. Exit normally; 4D marks
the session finished.

Hard termination: - Terminate the child only after graceful stop timeout
or explicit `terminate()`. - No final transcript guarantee. - Must not
leave worker state or callbacks alive.

Restart/recovery: - Do not restart after a requested stop, invalid
configuration, startup failure, protocol violation or CLI-reported
non-retryable error. - For unexpected crashes or prolonged
unresponsiveness, a bounded retry policy may be implemented (proposal:
at most five retries in ten minutes, with backoff and a 45-second
unresponsive threshold). Make retry opt-in or document it clearly; never
silently duplicate transcript segments after restart.

## 8. Platform, backend and packaging matrix

  -------------------------------------------------------------------------------
  Target            Build             Audio                     Backend policy
  ----------------- ----------------- ------------------------- -----------------
  macOS Universal   Build arm64 and   miniaudio or              CPU + Metal; Core
                    x86_64            AVAudioEngine/CoreAudio   ML optional only
                    separately, then                            after
                    `lipo`; verify                              model-specific
                    both slices                                 validation

  Windows x64       Native MSVC x64   miniaudio/WASAPI shared   CPU baseline;
                    build             mode                      Vulkan/CUDA
                                                                optional only if
                                                                packaged, signed
                                                                and tested
  -------------------------------------------------------------------------------

### 8.1 macOS

-   Minimum OS target: macOS 12+ as a proposal; confirm against 4D and
    QVAC dependencies before freezing.
-   Build both `arm64` and `x86_64` from the same source commit and
    compatible dependency pins.
-   Combine with `lipo -create`.
-   Verify with `lipo -info` and architecture-specific smoke tests.
-   Use system frameworks dynamically; do not attempt to statically link
    Apple system frameworks.
-   Test microphone TCC permission from the actual signed CLI when
    launched by a 4D host. The permission prompt may be attributed to
    the host application; document required host microphone usage
    description and provide stdin mode as a fallback if necessary.
-   Core ML sidecars are opt-in and must have a verified cache
    directory, model compatibility and fallback behavior.

### 8.2 Windows

-   Native Windows x64 build with MSVC and CMake.
-   Use static MSVC runtime (`/MT`) and static third-party libraries
    wherever feasible.
-   WASAPI shared mode for microphone capture.
-   Windows ARM64 is out of scope for v1.
-   Windows services/background sessions may not have an interactive
    audio endpoint; document this.
-   CPU-only is the safest initial backend. Add Vulkan or CUDA only
    after binary, loader, signing and auto-selection behavior are
    proven.

### 8.3 Backend selection

-   `auto` chooses only among backends compiled and available on the
    machine.
-   Explicit unavailable backend fails fast with a structured error.
-   Any fallback from an automatically selected backend must be surfaced
    in a status/warning event naming requested and effective backend.
-   Do not silently fall back.
-   Keep Core ML and optional GPU runtime sidecars out of the default
    path until measured and validated.

### 8.4 Static linking and dependency audit

Static-link ggml, Parakeet and other third-party libraries where the
toolchain allows. Platform system frameworks remain dynamic by design.
If any non-system DLL/dylib remains: - list it in the dependency
inventory, - ship it in the supported Resources location, - sign it, -
verify its load path, - include its license notice.

Inspect macOS dependencies with `otool -L`; inspect Windows dependencies
with `dumpbin /dependents`. Fail release acceptance if unexpected
runtime dependencies appear.

## 9. Repository structure and template integration

Initialize from `miyako/4d-component-template`, preserving its metadata,
project layout, scripts and release workflows. Do not replace
template-managed files with an independently invented layout.

Suggested domain layout:

``` text
transcribepsy2/
  template.json
  package.json
  release-policy.json
  workflow-contract.json
  .github/workflows/                 # exactly the template-prescribed workflows
  cli/
    CMakeLists.txt
    src/
      main.cpp
      arguments.cpp
      protocol.cpp
      session.cpp
      audio/
        audio.h
        audio.cpp
        capture_macos.mm             # only if native AVAudioEngine is selected
        capture_windows.cpp          # only if native WASAPI is selected
      segmenter.h
      segmenter.cpp
      inference/
        engine.cpp
        model.cpp
        utterance.cpp
      permission_mac.mm
      permission_win.cpp
    third_party/                     # pinned engine/dependencies or vcpkg manifest
  component/transcribepsy2/
    Project/
      transcribepsy2.4DProject
      Sources/Classes/
        Transcriber.4dm
        _CLI.4dm
        _Process.4dm
        _TranscriberAgent.4dm       # if needed by worker design
      Sources/Methods/
        _CaptureError.4dm
        _TranscriberRelay.4dm
        _TranscriberWorker.4dm
    Documentation/Classes/
      Transcriber.md
    Resources/
      bin/macOS/transcribepsy2-cli
      bin/Windows/transcribepsy2-cli.exe
      licenses/
  tests/
    cli-contract.json
    cli/
    host/
    fixtures/
  docs/
    architecture.md
    cli.md
    protocol.md
    models.md
    audio.md
    signing.md
    performance.md
  scripts/
```

The supplied prototype contains useful starter material for protocol
framing, audio queueing, adaptive segmentation, microphone permission
checks, worker orchestration and CLI contract tests. Treat it as a
reference implementation, not as proof that every path is complete or
production-ready. Review and port the useful code into the initialized
template while preserving template conventions.

## 10. Signing, licensing and release

### 10.1 Licensing

The supplied proposals identify: - QVAC Fabric Speech / ggml licensing
and notices. - TranscribePsy2 model weights under Apache 2.0, with the
model announcement describing research/educational intended use. -
miniaudio license if that library is used.

Before commercial redistribution, legal review must confirm the model's
exact license text and any intended-use restrictions. Preserve all
upstream LICENSE and NOTICE files under `Resources/licenses/`. Maintain
a dependency inventory/SBOM and pin every third-party source.

### 10.2 macOS signing

Use the component template's Developer ID Application signing and
notarization path: - hardened runtime, - secure timestamp, - sign
executable and any shipped dynamic libraries, - notarize the final
distributable, - staple and verify the ticket.

Do not modify signed binaries after signing. Local unsigned builds may
be used for development but are not production release artifacts.

### 10.3 Windows signing

The supplied proposals note that the referenced template's current
signing support may not include Windows Authenticode. Treat Windows
signing as an explicit release-workflow task: - Authenticode SHA-256
signing and trusted timestamp. - Sign every shipped executable and
DLL. - Verify with SignTool. - Prefer Azure Trusted Signing or the
organization's approved signing service. - Add a fail-closed version
policy gate equivalent to the macOS gate. - Do not claim Windows signed
release readiness until the workflow is implemented and verified.

### 10.4 Release discipline

Follow the template's release policy: - prefix-free SemVer tags (for
example `0.1.0`, not `v0.1.0`); - synchronized version in
package/template metadata and CLI; - artifacts built from the same
immutable commit; - provenance/build manifest for each target; - no
stale/mixed artifacts in final assembly; - acceptance evidence stored
with the release; - exactly the workflows prescribed by the template
(the supplied meta proposal identifies Build, Bump version and CI).

## 11. Testing and acceptance criteria

### 11.1 CLI contract tests

At minimum: - `--version` returns valid protocol/version JSON and exit
0. - `--help` is stable and usable. - `devices` returns structured
device data on both platforms. - `permission` distinguishes authorized,
denied, restricted, not-determined and unknown where applicable. -
`check --model` verifies file, model compatibility, backend and memory
fit. - `transcribe --wav` on a known 16 kHz mono fixture produces a
final event and exit 0. - `serve` emits `ready`, streams events, handles
`flush`, `pause`, `resume`, `get_stats`, `stop` and stdin EOF. - Invalid
args, missing model, invalid language, unsupported backend, malformed
control JSON, malformed UTF-8 and wrong PCM format produce structured
errors and documented exit codes. - Paths containing spaces, quotes,
backslashes and non-ASCII characters survive 4D quoting and native
argument parsing on both platforms. - stdout remains protocol-only;
stderr remains diagnostics-only. - Every event is LF-terminated and
flushed.

### 11.2 4D host tests

-   Correct namespaced construction and CLI resource resolution.
-   Start returns without blocking the UI.
-   Running state occurs only after `ready`.
-   Partial replacement and final append semantics.
-   Stop flushes final utterance and exits.
-   Hard terminate works from a fresh component instance during
    `On Exit`.
-   Duplicate start rejected.
-   Stale generation cannot stop replacement session.
-   Callback exceptions are contained and do not stop protocol parsing.
-   Slow callbacks do not block stdout consumption.
-   Unexpected process exit is surfaced with stderr and exit code.
-   Restart behavior, if enabled, does not duplicate transcript commits.
-   All required host argument types, unsupported types and NUL
    rejection are tested.

### 11.3 Model/audio tests

-   Exact GGUF compatibility on the pinned engine revision.
-   Each advertised language tested.
-   VAD boundary quality and phrase-loss measured.
-   Partial stability and final correction behavior measured.
-   Microphone device switching and disconnect behavior.
-   Silence, noise, multiple speakers, accents, fast speech and
    long-form speech.
-   Queue overrun behavior and timestamp continuity.
-   Graceful shutdown while speaking and while inference is queued.
-   Memory usage and multiple-session limits.

### 11.4 Performance acceptance

Measure on representative Intel Mac, Apple Silicon Mac and Windows x64
hardware: - model load time, - time to first partial/final, - utterance
inference time, - real-time factor (RTF = inference time / audio
duration), - CPU/GPU use, - peak resident memory, - queue depth, -
dropped samples, - long-session stability.

Set numeric performance targets only after measurements. A sustained
inference rate slower than incoming speech will grow the queue and must
be addressed or surfaced as a limitation.

### 11.5 Release acceptance

A local successful build is not equivalent to release readiness. Report
each gate separately: - build passed, - CLI contract passed, - model
smoke test passed, - host integration passed, - Intel macOS passed, -
Apple Silicon macOS passed, - Windows x64 passed, - signing passed, -
notarization passed, - package/install test passed.

Use `not_run` distinctly from `passed`. Do not claim cross-platform
acceptance based on a single development machine.

## 12. Implementation roadmap

**Phase 0 --- pin and verify the engine** 1. Select immutable
`qvac-fabric-speech.cpp` commit. 2. Build a minimal native test against
that commit. 3. Load both GGUF model families. 4. Verify transcription
quality with WAV fixtures. 5. Verify native stream API compatibility per
exact model. 6. Document effective chunking, language routing and
finalize behavior. 7. If native streaming fails, establish VAD utterance
mode as the supported path.

**Phase 1 --- standalone CLI** 1. Implement `--version`, `devices`,
`permission`, `check`. 2. Implement `transcribe --wav` and prove
deterministic inference. 3. Implement `serve` with mic source, audio
normalization and VAD. 4. Implement NDJSON protocol, controls, lifecycle
and stderr diagnostics. 5. Add bounded queues, overrun reporting and
stats.

**Phase 2 --- platform builds** 1. macOS arm64 and x86_64. 2. Windows
x64. 3. Static-link audit and backend validation. 4. Microphone
permission tests on actual signed host/CLI. 5. Package CLI binaries
under component Resources.

**Phase 3 --- 4D component** 1. Initialize from the component template.
2. Implement `_CLI` and `_Process` using template behavior. 3. Implement
public `Transcriber` facade and per-session worker. 4. Add callback
relay and immutable event snapshots. 5. Add generation-bound
stop/terminate semantics. 6. Add host contract and smoke tests.

**Phase 4 --- hardening and release** 1. Performance and long-run tests.
2. Language/model capability documentation. 3. Signing and notarization.
4. Windows Authenticode workflow. 5. Provenance manifests, acceptance
evidence and package validation. 6. Publish only after all required
gates pass.

## 13. Decisions that must remain open until verified

Do not resolve these by assumption:

1.  Does the pinned Parakeet API support native streaming for each exact
    TranscribePsy2 GGUF?
2.  Does the 250M EU-sub model support the same stream API and chunk
    policy as 0.6B?
3.  Does the GGUF build support clean mode, auto language routing and
    CAFE adapters?
4.  Which VAD/EOU API is exposed in the pinned build, and how does it
    compare with the prototype's adaptive-energy segmenter?
5.  Is `miniaudio` sufficient for reliable macOS microphone permission
    and device handling when launched by a 4D host, or is
    AVAudioEngine/native permission handling required?
6.  Does the selected engine build support Metal and optional Core ML
    for the exact model?
7.  Which Windows GPU backend, if any, is worth shipping in v1?
8.  What are the measured latency, WER, memory and sustained throughput
    figures on target hardware?
9.  What are the exact current licensing and intended-use terms for
    model redistribution and commercial use?
10. What Windows signing service and release workflow are approved?

Each answer must be captured in a short engineering decision record and
reflected in tests/documentation.

## 14. Source material used

This document consolidates: - `gpt.md` - `mistral.md` - `gemini.md` -
`grok.md` - `meta.md` - the nested `transcribepsy2.zip` prototype,
including its README, C++ CLI/audio/protocol/segmenter sources, 4D
class/worker sources and CLI contract tests.

Reference repositories and technical sources named in the supplied
proposals: - QVAC Fabric Speech:
https://github.com/tetherto/qvac-fabric-speech.cpp - TranscribePsy2
technical announcement:
https://huggingface.co/blog/qvac/transcribepsy2 - 4D component template:
https://github.com/miyako/4d-component-template - Dashboard
process/lifecycle example: https://github.com/miyako/dashboard - 4D
SystemWorker API: https://developer.4d.com/docs/API/SystemWorkerClass

**Developer instruction:** treat the exact pinned upstream source and
actual build/test results as authoritative for API signatures, flags,
model capabilities and platform behavior. This specification is the
consolidated product and architecture target; all assumptions explicitly
listed as open items must be verified before they are presented as
supported behavior.
