# Audio

## Capture and formats

The CLI uses miniaudio (the copy vendored by the pinned engine, compiled with
only the Core Audio and WASAPI backends) for capture, channel mixing,
resampling and file decoding. Everything reaching the segmenter is 16 kHz mono
float32. 4D never resamples.

| Source | Input | Overrun policy |
| --- | --- | --- |
| `mic` | default or selected capture device, any rate/channels | queue bounded by `--max-queue-ms`; oldest audio dropped, `audio_overrun` warning with sample count and time, open utterance finalized, clock advanced over the gap |
| `stdin` | raw `s16le` or `f32le`, 16 kHz mono | back-pressure (the reader blocks) |
| `file` | WAV/FLAC/MP3 via miniaudio, `realtime` or `fast` pacing | back-pressure |

## Segmentation (vad-utterance strategy)

20 ms frames, adaptive energy VAD (ported from the prototype):

* noise floor tracks quickly downward and slowly upward, frozen during speech;
* a frame is voiced above `max(--vad-threshold-db, noise floor + --vad-margin-db)`;
* `--min-utterance-ms` of voice opens an utterance, including
  `--vad-pre-roll-ms` of earlier audio;
* `--vad-hangover-ms` of silence closes it (150 ms of the trailing silence is
  kept as right context);
* `--max-utterance-ms` forces a cut at the quietest 100 ms of the last 2 s.

These are starting points from the prototype, not tuned values: benchmark on
quiet speech, noise, microphones and languages before freezing them.

## Permissions

* **macOS:** TCC attributes microphone access to the responsible process,
  the 4D application or merged host app, which must declare
  `NSMicrophoneUsageDescription`. `permission --request` triggers the prompt.
  A hardened-runtime signed CLI also needs the
  `com.apple.security.device.audio-input` entitlement
  (`cli/platform/macos/entitlements.plist`). Apple release signing applies and
  verifies it on the CLI executable; see D13 in [decisions.md](decisions.md).
  The executable embeds an Info.plist for direct Terminal use.
* **Windows:** no per-app consent for unpackaged desktop apps. `permission`
  reports the consent-store switches (`HKLM`/`HKCU ...\ConsentStore\microphone`
  and `NonPackaged`); a denial surfaces as `device_open_failed`. Windows
  services may have no interactive audio endpoint.

Loopback (system audio) capture is not implemented in v1.
