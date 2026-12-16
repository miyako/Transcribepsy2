# Protocol v1

## Framing

* stdout only, UTF-8, one JSON object per line, LF-terminated on both
  platforms, one `fwrite` + `fflush` per frame.
* At most 256 KiB per line. A larger frame is not written; a non-fatal
  `error` frame with code `frame_too_large` names its kind instead.
* Envelope: `{"protocol":1,"kind":<Text>,"seq":<n>, ...}`. `seq` starts at 1
  and strictly increases within a process. `serve` frames also carry
  `"session"`. Exception: `--version` prints exactly
  `{"protocol":1,"version":"<component version>"}`.
* Audio times `t0`, `t1` are integer milliseconds on the session sample clock
  (captured audio, including paused or dropped spans), not wall-clock time.
* stderr is plain text, one diagnostic per line. Non-empty stderr is not a
  failure; exit status and frames are.

## One-shot replies

`devices`, `permission`, `check` and `transcribe` print zero or more `warning`
frames followed by exactly one result frame (`devices`, `permission`, `check`,
`final`), or one fatal `error` frame.

```json
{"protocol":1,"kind":"devices","seq":1,"devices":[{"id":"BuiltInMicrophoneDevice","name":"MacBook Pro Microphone","kind":"capture","isDefault":true}]}
{"protocol":1,"kind":"permission","seq":1,"microphone":"notDetermined","requested":false,"requestSupported":true}
{"protocol":1,"kind":"final","seq":1,"id":"file","t0":0,"t1":4658,"text":"…","languageRoute":"auto","isFinal":true,"durationMs":29.0,"rtf":0.0062,"backend":"MTL0","loadMs":87.1}
```

Device ids are the Core Audio device UID or the WASAPI endpoint id.

## serve frames

| kind | Fields (besides the envelope) |
| --- | --- |
| `status` | `state`: `starting`, `listening`, `paused`, `stopping` (+ `reason`), `stopped` |
| `ready` | `version`, `model`, `modelType`, `modelVariant`, `backend`, `requestedBackend`, `languageRoute`, `source`, `device`, `deviceName`, `sampleRate` (16000), `channels` (1), `strategy` (`vad-utterance`), `effectiveChunkMs` (null), `partialIntervalMs`, `maxQueueMs`, `overrunPolicy` (`drop-oldest` / `backpressure`), `vad` {mode, thresholdDb, marginDb, hangoverMs, preRollMs, minUtteranceMs, maxUtteranceMs}, `threads`, `loadMs` |
| `speech` | `state:"started"`, `id`, `t0` (+ `continued:true` after a max-length cut); `state:"ended"`, `id`, `t1`, `reason` (`silence`, `max_length`, `flush`, `pause`, `overrun`, `stop`, `eof`) |
| `partial` | `id`, `t0`, `t1`, `text`, `languageRoute`, `isFinal:false`, `durationMs` |
| `final` | `id`, `t0`, `t1`, `text`, `languageRoute`, `isFinal:true`, `durationMs`, `rtf` |
| `stats` | `state`, `audioSeconds`, `processedSeconds`, `decodedAudioSeconds`, `queueMs`, `droppedSamples`, `pausedSamples`, `skippedPartials`, `utterances`, `rtf` |
| `warning` | `code` (`backend_fallback`, `insufficient_memory`, `audio_overrun`, `pcm_truncated`), `message` |
| `error` | `code`, `message`, `fatal`, optional `id` |
| `stopped` | `reason` (`requested`, `input_closed`, `eof`, `signal`, `output_closed`), `audioSeconds`, `wallSeconds`, `utterances`, `droppedSamples` |

Order of a session: `status:starting` → (`warning`…) → `ready` →
`status:listening` → … → `status:stopping` (when stopped by request, EOF of the
control channel or a signal) → final `stats` → `status:stopped` → `stopped`.
A fatal startup error replaces `ready` and ends the stream.

## Semantics

* `languageRoute` is the requested routing (`auto`, `en`, `other`), not a
  detected language: the pinned engine does not report one.
* Every `speech:started` id receives exactly one `final` (possibly with empty
  text, for example a VAD false alarm), or a non-fatal `inference_failed`
  error naming the id. A final may arrive without any partial. No id is
  finalized twice.
* A `partial` replaces the previous partial of the same id; the final is
  authoritative and is never built from partials. Partials are emitted only
  when the text changed, and are skipped (counted in `skippedPartials`) while
  the audio backlog exceeds one partial interval.
* Utterances that reach `--max-utterance-ms` are cut at the quietest 100 ms of
  their last 2 s; speech continues under a new id with `continued:true`.

## stdin control (mic and file sources)

One JSON object per line: `{"cmd":"pause"}`, `{"cmd":"resume"}`,
`{"cmd":"flush"}`, `{"cmd":"get_stats"}`, `{"cmd":"stop"}`. Invalid JSON gives
a non-fatal `error` with code `invalid_control`; an unknown command gives
`unknown_command`; lines over 64 KiB are rejected. EOF means graceful stop.

* `pause`: finalize the open utterance, then discard captured audio (counted in
  `pausedSamples`) until `resume`; the clock keeps advancing.
* `flush`: finalize the open utterance without stopping.
* `get_stats`: emit a `stats` frame.
* `stop`: stop capture, process queued audio, finalize, emit `stopped`, exit 0.

With `--source stdin`, stdin carries raw PCM only (no control channel); EOF
ends the stream. A trailing partial sample is ignored with a `pcm_truncated`
warning.
