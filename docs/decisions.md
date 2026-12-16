# Decisions, evidence and open items

## Decision records

**D1 — Identity.** Repository/component `Transcribepsy2` (matches the GitHub
remote `miyako/Transcribepsy2`, case preserved; DESIGN.md's lowercase name was
superseded), namespace `TranscribePsy2`, class `Transcriber`, CLI
`transcribepsy2-cli`, language C++17.

**D2 — Engine pin.** `tetherto/qvac-fabric-speech.cpp` at
`931b63be72e825671e3adc996139dd3a755d39a6` and the fabric ggml it pins
(`tetherto/qvac-fabric-llm.cpp` `3cefcca8107194a372f015b13f27cd1aac301b67`),
fetched as GitHub archives verified by SHA-256 in `cli/CMakeLists.txt`.
Static linking, `GGML_BACKEND_DL=OFF`, embedded Metal library, OpenMP off,
`PARAKEET_COREML=OFF`.

**D3 — Streaming strategy: `vad-utterance`.** The 250M-EU-sub GGUF loads as
standard TDT with an empty model variant. For standard TDT, the pinned engine's
`stream_start` re-encodes 30 s windows and rejects explicit chunks below 30 s,
so native streaming is not used. The CLI segments with an adaptive energy VAD
and calls `Engine::transcribe_samples` per utterance (partials by re-decoding).
`ready.strategy` discloses this. Native streaming for full TranscribePsy EU
models (the engine defaults to 2 s chunks there) stays open until verified
per exact GGUF.

**D4 — Language.** `--language` maps to the engine's TranscribePsy EU routing
values `auto`, `en`, `other`. For a model whose variant is not
`transcribepsy*`, `en`/`other` are rejected (`invalid_language`) rather than
silently ignored. Frames report `languageRoute`, never a detected language.

**D5 — Capture.** miniaudio (vendored by the pinned engine), Core Audio and
WASAPI backends only. One capture stack.

**D6 — Exit codes** 0/2/3/4/5 as in [cli.md](cli.md) (the DESIGN.md mapping;
the template's 0/2 convention is a subset). Fatal errors are stdout `error`
frames plus a stderr line.

**D7 — Errors on stdout, diagnostics on stderr.** stderr is plain text so the
host keeps it as a diagnostic tail without parsing.

**D8 — Async 4D design.** Session worker per epoch, separate callbacks worker,
timer worker for the graceful-stop deadline, component session registry for
`terminate()` from a fresh instance. No automatic restart (DESIGN.md §7.5
allows opt-in retries; not implemented).

**D9 — GPU fallback is reported.** Apple's runtime Metal compiler fails when
the *executable's path* contains a quote character (it passes the path
unquoted). ggml then runs on CPU. The CLI detects "GPU backend compiled, CPU
effective" under `--backend auto` and emits `backend_fallback` with the cause;
explicit `--backend metal` fails with `backend_unavailable`. Paths with spaces
or non-ASCII characters are not affected (verified). Install the component in
a path without `'` or `"`.

**D10 — Host callback errors.** 4D does not route errors raised by host code
in a callback to the component's `ON ERR CALL`; the error aborts the relay
method. The relay therefore decrements the pending count before calling and
marks the callback as running; a mark found at the next message is counted in
`callbackErrors` (`callback_aborted`). Parsing is unaffected.

**D11 — Host test inputs.** CI has no model, so `tests/host/contract.json` is
model-free (validation, protocol, failure lifecycle, quoting, execution
checks). `scripts/test_4d.py` accepts optional extra request fields through
`HOST_TEST_REQUEST` (it cannot override runner fields); with `model`, `audio`
and `texts`, the Smoke fixture also runs three real sessions (fast file with
slow and failing callbacks; real-time with pause/resume/flush/stats/stop;
`terminate()` from a fresh instance). That part is local evidence that the
fixture checks itself; the runner's contract stays the acceptance gate.

**D12 — Template test adaptations.** `tests/test_host_runner.py` validates the
runner with the template's original exact-case contract
(`tests/fixtures/template-host-contract.json`); this destination uses the
semantic `caseCount` mode. Fresh-template fixture tests skip when
`cli-starters/` is absent, like `test_initializer.py`. `build_cli.py` builds in
parallel with a 1 h command timeout; the host run timeout is 300 s.

## Evidence (local, 2026-12-16)

Machine: Apple M5 Pro, macOS 27 (Darwin 27.3.0), AppleClang (Xcode CLT),
CMake 4.5.1, tool4d 20.7 build 101905 (arm64, pinned SHA-256).

| Check | Status | Evidence |
| --- | --- | --- |
| C++ unit tests (CTest) | passed | `build_cli.py --target macos-arm64` |
| Native CLI contract, macOS arm64 | passed | `tests/cli-contract.json` (12 vectors) |
| Python CLI tests (model-free) | passed | `tests/test_cli.py` CppCLI |
| Real-model CLI tests | passed | `tests/test_cli.py` ModelTests with 250M Q8_0, `say` fixtures |
| Python suite | passed | `python3 -m unittest discover -s tests` (264 tests, 70 skipped) |
| Source 4D host contract | passed | `scripts/test_4d.py`, arm64 CLI staged locally |
| Source 4D host with real model | passed | `HOST_TEST_REQUEST` (fixture self-check, see D11) |
| 4D compilation (x86_64_generic, arm64_macOS_lib) | passed | `compile_component.py`, `build/compile-status.json` |
| macOS x64 CLI | not_run | needs native Intel CI |
| Windows x64 CLI build/run | not_run | needs native Windows CI; MSVC build of the engine unverified |
| Universal macOS assembly, ZIP packaging, compiled host test | not_run | packaging requires same-commit macOS x64 and Windows artifacts |
| Windows 4D, Intel 4D | not_run | |
| Microphone capture under a 4D host | not_run | tool4d runs headless; manual check required |
| Dependency-manager install | not_run | no release |
| Signing / notarization / Authenticode | not_run | policy unsigned |

`release_ready: false`.

## Open items

1. Native CI for macos-x64 and windows-x64 (MSVC static build of the engine,
   `dumpbin /dependents` review), then assembly, packaging and the compiled
   host test of the exact ZIP.
2. Signing: `scripts/sign_release.py` must apply
   `cli/platform/macos/entitlements.plist` (`audio-input`) when signing the
   CLI, or a hardened-runtime build cannot capture the microphone. Not needed
   while the policy is unsigned.
3. Native streaming per exact GGUF (D3), 0.6B model, `en`/`other` routing on a
   `transcribepsy-250m-eu` variant, clean mode: unverified.
4. VAD tuning, WER, long-session stability, multiple-session memory limits,
   Intel and Windows performance.
5. Model license review for redistribution and commercial use.
6. Windows signing service and workflow (central Authenticode enrollment).
