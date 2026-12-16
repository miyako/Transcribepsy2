# Architecture

Transcribepsy2 is a CLI-backed 4D component (the `miyako/4d-component-template`
architecture): 4D code launches the bundled native `transcribepsy2-cli` as a
separate process through `4D.SystemWorker`. There is no 4D plug-in, no TCP or
HTTP, no shell and no `PATH` lookup.

```text
4D host
 └─ cs.TranscribePsy2.Transcriber                    public facade (validation, state, control)
     ├─ cs._CLI / cs._Process                         generic: resolve Resources/bin, quote argv, synchronous runs
     ├─ CALL WORKER "TranscribePsy2.<epoch>"          one per session
     │    └─ _TranscriberWorker → _TranscriberAgent    owns one long-lived SystemWorker
     │         stdin  : NDJSON control lines (or raw PCM in stdin mode)
     │         stdout : NDJSON protocol frames  → line buffer → validation → dispatch
     │         stderr : diagnostics tail
     ├─ CALL WORKER "TranscribePsy2.callbacks.<epoch>" host formulas, in order, with copied frames
     └─ CALL WORKER "TranscribePsy2.timer.<epoch>"     graceful-stop deadline

transcribepsy2-cli serve (one process, one engine, one model)
 capture thread (miniaudio: Core Audio / WASAPI)  → 16 kHz mono f32
 → bounded AudioQueue (mic: drop-oldest + reported; file/stdin: back-pressure)
 → main thread: Segmenter (20 ms frames, adaptive energy VAD)
      → Engine::transcribe_samples(utterance)   partial (re-decode) / final
 → Emitter (one fwrite + fflush per frame, seq under a mutex)
 control thread: stdin lines → command queue (pause, resume, flush, get_stats, stop; EOF = stop)
```

## Component rules

* One session = one CLI process = one loaded model. `start()` on an instance
  with an active session fails with `already_running`; separate instances may
  run separate sessions, subject to memory (`check()` reports the fit).
* The session state is a shared object. `status` becomes `running` only after a
  valid `ready` frame.
* Every stdout line is validated: JSON object, numeric `protocol` equal to 1
  (type checked before comparison), Text `kind`, strictly increasing `seq`,
  `session` equal to the epoch passed with `--session`. A violation, or a line
  longer than 256 KiB, fails the session (`invalid_protocol`) and terminates
  the process.
* All control is bound to the epoch: worker names contain it, and the worker
  ignores messages for another epoch. A message sent to a retired session's
  worker name starts a worker that kills itself immediately.
* `terminate()` from a fresh instance uses the component's session registry
  (`Storage.TranscribePsy2_sessions`) and waits a finite time.
* Callbacks run on their own worker so slow host code cannot stall stdout
  parsing. Partial and stats callbacks are dropped beyond 256 pending; finals,
  errors and status changes never are.
* Generic process code (`_CLI`, `_Process`, `_CaptureError`) contains no
  transcription logic.

## CLI rules

* All fixed configuration is on argv; stdout is protocol-only, stderr is
  diagnostics-only. Every rejection names the option and value.
* The engine is not re-entrant, so all inference runs on the main thread;
  capture never runs inference.
* Graceful stop: stop capture, drain queued audio, flush the open utterance,
  emit its final, emit `stats`, `status:stopped` and `stopped`, exit 0.
* Never silent: audio overruns, GPU fallback, truncated stdin PCM, skipped
  partials and memory-fit failures are reported.

See [protocol.md](protocol.md), [cli.md](cli.md), [audio.md](audio.md),
[models.md](models.md) and [decisions.md](decisions.md).
