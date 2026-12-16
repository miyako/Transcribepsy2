# Models

Weights are not bundled or downloaded by the component. Pass an absolute path
to a GGUF file in `options.model`.

| Model | Repository | File | Size | SHA-256 | Status |
| --- | --- | --- | --- | --- | --- |
| TranscribePsy2-250M-EU-sub Q8_0 | [`qvac/TranscribePsy2-250M-EU-sub-ggufs`](https://huggingface.co/qvac/TranscribePsy2-250M-EU-sub-ggufs) @ `f1e93df6b578d31f9f48a74b588f3de6c7206cab` | `transcribepsy2-250m-eu-sub-q8_0.gguf` | 304,893,824 B | `83192e316b0049561715e7793ae457454b271c4aa768ac374200a357bfcea15f` (matches the repository's `SHA256SUMS`) | loaded and transcribing (macOS arm64, Metal and CPU) |
| TranscribePsy2-250M-EU-sub Q5/Q4 imat | same | `…-q5_0-imat.gguf`, `…-q4_0-imat.gguf` | | listed in `SHA256SUMS` | not tested |
| TranscribePsy2-0.6B Q8_0/Q5/Q4 | `qvac/TranscribePsy2-0.6B-ggufs` | | | | not tested |

## Capability table (pinned engine `931b63be…`)

| Capability | 250M-EU-sub Q8_0 | 0.6B |
| --- | --- | --- |
| Loads as | `tdt`, `parakeet.model_variant` empty | not tested |
| Complete-utterance transcription | verified (English TTS fixtures, exact text) | not tested |
| Native engine streaming | not used: standard TDT push streams default to 30 s windows and reject shorter explicit chunks | not tested (the engine defaults full TranscribePsy EU to 2 s chunks; unverified) |
| `--language en` / `other` routing | rejected (`invalid_language`): the engine only routes variant `transcribepsy-250m-eu` | not tested |
| Clean mode | not exposed | not exposed |
| Metal (macOS arm64) | verified; see the quote-path limitation in [decisions.md](decisions.md) | not tested |
| Core ML sidecars | not built (`PARAKEET_COREML=OFF`) | |

Published language coverage is European only (8 languages for 250M-EU-sub,
25 for 0.6B); only English was exercised here. Do not advertise Japanese or
general multilingual recognition.

## Measurements (one machine, not targets)

Apple M5 Pro, macOS 27, arm64 build, 4.66 s English utterance, 250M Q8_0:

| Backend | Load | Decode | RTF | Peak RSS |
| --- | --- | --- | --- | --- |
| Metal (`MTL0`) | 87–146 ms | 29–36 ms | 0.006–0.008 | ~0.5 GB |
| CPU | 201–212 ms | 79–96 ms | 0.017–0.021 | ~0.54 GB |

`check` projects 747 MB required for a 20 s utterance. Intel macOS and Windows
x64 are not measured. Benchmark 0.6B Q8_0 and representative hardware before
choosing a default model.

## License

The model card states Apache-2.0 with a research/educational intended use.
Legal review must confirm the exact terms before commercial redistribution.
