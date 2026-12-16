# transcribepsy2-cli

```text
transcribepsy2-cli --version | --help
transcribepsy2-cli devices
transcribepsy2-cli permission [--request]
transcribepsy2-cli check --model <gguf> [engine options] [--require-fit]
transcribepsy2-cli transcribe --model <gguf> --wav <audio> [engine options] [--prewarm]
transcribepsy2-cli serve --model <gguf> [engine options] [serve options]
```

Each argument is one argv element (UTF-8; `wmain` + UTF-8 conversion on
Windows). Options may appear once; unknown options, missing values, invalid
UTF-8 and out-of-range values are rejected with `invalid_arguments` naming the
option and value.

## Engine options (check, transcribe, serve)

| Option | Values | Default |
| --- | --- | --- |
| `--model` | path to a TranscribePsy2 GGUF; must exist, be a regular file and start with `GGUF` | required |
| `--backend` | macOS `auto`, `cpu`, `metal`; Windows `auto`, `cpu`, `vulkan`, `cuda` (only if compiled) | `auto` |
| `--language` | `auto`, `en`, `other` (TranscribePsy EU routing; requires a model whose variant is `transcribepsy*`) | `auto` |
| `--threads` | 0–256, 0 = engine default | 0 |
| `--log-level` | `error`, `warn`, `info`, `debug` (stderr) | `warn` |

`auto` uses a compiled GPU backend when it initializes; if a GPU backend is
compiled in but the engine ends up on CPU, a `backend_fallback` warning names
the effective backend and the reason. An explicit backend that is not compiled
or has no device fails with `backend_unavailable`.

## serve options

| Option | Values | Default |
| --- | --- | --- |
| `--source` | `mic`, `stdin`, `file` | `mic` |
| `--device` | `default` or an `id` from `devices` (mic only) | `default` |
| `--file`, `--file-pace` | audio file (WAV/FLAC/MP3); `realtime` or `fast` (file only) | `realtime` |
| `--pcm-format` | `s16le` or `f32le`, 16 kHz mono (stdin only) | `s16le` |
| `--session` | 1–64 of `A-Z a-z 0-9 . _ -`, echoed in every frame | random 32 hex |
| `--vad` | `energy` | `energy` |
| `--vad-threshold-db` | -90–0 | -45 |
| `--vad-margin-db` | 0–40 | 10 |
| `--vad-hangover-ms` | 100–5000 | 600 |
| `--vad-pre-roll-ms` | 0–2000 | 300 |
| `--min-utterance-ms` | 20–5000, < max | 200 |
| `--max-utterance-ms` | 2000–60000 | 20000 |
| `--partial-interval-ms` | 0 (off) or 100–60000 | 700 |
| `--max-queue-ms` | 1000–600000, ≥ max utterance | 30000 |
| `--stats-interval-ms` | 0 (on request only) – 3600000, audio time | 5000 |
| `--no-prewarm` | skip the engine's cold-start warm-up | warm-up on |
| `--require-fit` | fail (`insufficient_memory`) instead of warning when the memory-fit projection fails | warn |

`transcribe` loads the model without warm-up unless `--prewarm` is given.

## Exit codes

| Code | Meaning | Error codes |
| --- | --- | --- |
| 0 | success or requested stop (including stop by signal or EOF) | |
| 2 | invalid arguments or configuration | `invalid_arguments`, `backend_unavailable`, `invalid_language` |
| 3 | model missing, unreadable, incompatible, failed to load, does not fit | `model_not_found`, `unsupported_model`, `model_load_failed`, `insufficient_memory` |
| 4 | audio device, permission, capture or input file | `device_not_found`, `device_open_failed`, `device_start_failed`, `audio_unavailable`, `file_open_failed` |
| 5 | inference, protocol or internal failure | `inference_failed` (one-shot), others |

A fatal error is written as an `error` frame (`fatal:true`) on stdout and as
`transcribepsy2-cli: error: <code>: <message>` on stderr. In `serve`, a
non-fatal `inference_failed` names the utterance and the session continues.

## Signals and EOF

SIGINT/SIGTERM (Windows console control events) and EOF on the control stdin
start a graceful stop (`stopped.reason` `signal` or `input_closed`). An explicit
`{"cmd":"stop"}` gives `requested`; the end of a file or stdin audio stream
gives `eof`; a failed stdout write gives `output_closed`. Hard termination
(SIGKILL, `SystemWorker.terminate()`) has no final guarantee.
