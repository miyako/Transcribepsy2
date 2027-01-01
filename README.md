# Transcribepsy2

## Approved 4D component migration

- The root `Info.plist` is authoritative at `21.0.0`; its `CFBundleShortVersionString` and `CFBundleVersion` must match `template.json` and `package.json`.
- Release archives use `<name>.4dbase/Contents/`, including `Contents/Info.plist`, `Contents/Resources/`, `Contents/Libraries/`, and `Contents/<name>.4DZ`. Source component folders retain their original project layout.
- **Build** is the only release dispatch. Its `mode` input defaults to `patch`; the integrated bump job reads the plist, commits and pushes synchronized source, and preflight/build/publication use the resulting SHA and prefix-free tag. `bump-version.yml` is retired. Earlier text describing a separate Bump workflow or an old package layout is superseded by this contract.


On-device, continuous speech-to-text for 4D with
[QVAC TranscribePsy2](https://huggingface.co/blog/qvac/transcribepsy2).
A real **CLI-backed 4D component**: the namespaced class
`cs.TranscribePsy2.Transcriber` launches the bundled native
`transcribepsy2-cli` through `4D.SystemWorker`, which loads one GGUF model per
session, captures and segments audio, runs the Parakeet engine and streams
transcript events back as NDJSON. It is not a 4D plug-in, opens no TCP port and
runs no HTTP server.

| | |
| --- | --- |
| Repository / component | `Transcribepsy2` (`Transcribepsy2.4dbase`, `Transcribepsy2.zip`) |
| Namespace / class | `TranscribePsy2` → `cs.TranscribePsy2.Transcriber` |
| CLI | `transcribepsy2-cli` (C++17, CMake), `Resources/bin/{macOS,Windows}` |
| Engine | [`qvac-fabric-speech.cpp`](https://github.com/tetherto/qvac-fabric-speech.cpp) `931b63be…` + fabric ggml `3cefcca8…`, statically linked |
| Targets | macOS universal (arm64 + x86_64, macOS 12+), Windows x64; no Windows ARM64 |
| Models | not bundled; see [docs/models.md](docs/models.md) |

> **Status:** implemented and validated locally on Apple Silicon only (CLI,
> real-model lifecycle, source-mode 4D host, 4D compilation). Intel macOS,
> Windows, the packaged compiled component and signing are **not yet validated**;
> see [docs/decisions.md](docs/decisions.md) for the evidence matrix and open items.

## Use from 4D

```4d
var $t : cs.TranscribePsy2.Transcriber
var $state : Object
var $target : Text
$target:="macOS-universal"
If (Is Windows)
  $target:="Windows-x64"
End if
$t:=cs.TranscribePsy2.Transcriber.new($target)

$state:=$t.start(New object(\
  "model"; "/Users/me/Models/transcribepsy2-250m-eu-sub-q8_0.gguf"; \
  "source"; "mic"); \
  New object(\
  "onPartial"; Formula(Caption_partial($1)); \
  "onFinal"; Formula(Caption_final($1)); \
  "onStatus"; Formula(Caption_status($1)); \
  "onError"; Formula(Caption_error($1))))
// ... later
$t.stop()                 // graceful: final transcript of the open utterance, then exit
ALERT($t.getTranscript())
```

`start()` validates its options, launches the session asynchronously and
returns a shared state object at once (`status:"starting"`). The status becomes
`running` only after the CLI's `ready` frame. Callbacks run on a dedicated
callbacks worker with a copied frame; update forms from them with `CALL FORM`.
A partial replaces the previous partial of the same utterance `id`; a final
commits it. In the host's `On Exit`, call
`cs.TranscribePsy2.Transcriber.new($target).terminate()`: a fresh instance
terminates every running session of the component.

Synchronous helpers: `version()`, `devices()`, `permission($request)`,
`check($options)` and `transcribeFile($audio; $options)`. Full API, options,
events and state: [Transcriber](component/Transcribepsy2/Documentation/Classes/Transcriber.md).

**macOS microphone permission** is attributed to the host application (4D or
your merged app), which must declare `NSMicrophoneUsageDescription`. Windows
uses Settings › Privacy › Microphone › *Let desktop apps access your microphone*.

## How it works

```text
host ── cs.TranscribePsy2.Transcriber.start()
          └─ CALL WORKER "TranscribePsy2.<epoch>"   (_TranscriberAgent owns one SystemWorker)
               ├─ argv ───────────▶ transcribepsy2-cli serve --model … --session <epoch>
               ├─ stdin ──────────▶ {"cmd":"pause"|"resume"|"flush"|"get_stats"|"stop"}  (or raw PCM)
               ├─ stdout ◀───────── NDJSON frames: status, ready, speech, partial, final, stats, warning, error, stopped
               └─ CALL WORKER "TranscribePsy2.callbacks.<epoch>" ─▶ host formulas
```

Inside the CLI: capture (miniaudio: Core Audio / WASAPI) → 16 kHz mono float →
bounded queue → adaptive energy VAD → utterances → `Engine::transcribe_samples`
on one engine instance → protocol writer. TranscribePsy2 GGUFs load as standard
TDT models, for which the pinned engine's push stream re-encodes 30-second
windows, so the CLI uses the **`vad-utterance` strategy**: re-decoded partials
while speech is open and one final per utterance. `ready.strategy` reports it;
this is not token-by-token streaming. See [docs/architecture.md](docs/architecture.md),
[docs/protocol.md](docs/protocol.md), [docs/cli.md](docs/cli.md) and
[docs/audio.md](docs/audio.md).

### CLI contract

stdout carries NDJSON protocol frames only (UTF-8, one object per LF-terminated
line, flushed per frame, at most 256 KiB); stderr carries plain-text diagnostics.

| Invocation | Status / stdout / stderr |
| --- | --- |
| `transcribepsy2-cli --version` | 0 / `{"protocol":1,"version":"21.0.1"}` + LF / empty |
| `transcribepsy2-cli devices` | 0 / one `devices` frame |
| `transcribepsy2-cli permission [--request]` | 0 / one `permission` frame |
| `transcribepsy2-cli check --model <gguf>` | 0 / optional `warning` frames, one `check` frame |
| `transcribepsy2-cli transcribe --model <gguf> --wav <audio>` | 0 / optional `warning` frames, one `final` frame |
| `transcribepsy2-cli serve --model <gguf> [options]` | 0 / frame stream until stop, EOF or signal |
| Any fatal error | 2 arguments, 3 model, 4 audio, 5 runtime / `error` frame / diagnostic line |

```json
{"protocol":1,"kind":"error","seq":1,"code":"invalid_arguments","message":"--language must be one of auto, en, other, got \"ja\"","fatal":true}
```

Error messages name the offending option and value. Exit codes and every frame
are specified in [docs/cli.md](docs/cli.md) and [docs/protocol.md](docs/protocol.md).

## Development

```sh
python3 scripts/build_cli.py --root . --target macos-arm64   # pinned engine, unit + contract tests
python3 -m unittest discover -s tests -v
TRANSCRIBEPSY2_MODEL=/path/model.gguf python3 -m unittest tests.test_cli -v   # real-model tests (macOS `say` fixtures)
```

The first configure downloads the two pinned source archives and verifies their
SHA-256 (`cli/CMakeLists.txt`). Real-model 4D host evidence can be produced
locally by passing a model and audio file to the fixture through
`HOST_TEST_REQUEST` (see [docs/decisions.md](docs/decisions.md)).

The three inherited workflows (**CI**, **Bump version**, **Build**) are
validated against `workflow-contract.json` with `scripts/workflow_contract.py`
(install its pinned parser from `tooling/requirements-workflow.txt`).

This repository was initialized from
[`miyako/4d-component-template`](https://github.com/miyako/4d-component-template);
[AGENTS.md](AGENTS.md) is the canonical build, acceptance and release playbook.
Its workflow-building phase is described in
[workflow adoption](AGENTS.md#workflow-adoption-and-reference-boundaries).

## Install after release

These instructions install the **CLI-backed component and its bundled executable**,
not a native 4D plug-in. Component packaging and Dependency manager installation
do not install a plug-in in the host or satisfy that separate requirement.

In the host's Dependency manager add **GitHub** dependency `OWNER/REPOSITORY`
and choose the released tag/version. The asset must be exactly `REPOSITORY.zip`.
Alternatively declare in the host's `Project/Sources/dependencies.json`:

```json
{
  "version": 2100,
  "dependencies": {
    "Transcribepsy2": {"github": "miyako/Transcribepsy2", "tag": "21.0.0"}
  }
}
```

Reload the host and use your namespace. Manual installation: unzip and copy
`REPOSITORY.4dbase` into the host's `Components/` folder.
Local source dependencies point at the component package root, not the anchor.
`tests/host/environment4d.json` documents this mapping; automated runtime checks
install an isolated copy under `Components/` to test actual component loading.

### Release versions and Dependency Manager tags

Use **prefix-free component versions and tags**: `0.1.0`, not `v0.1.0`.
The version in `template.json`/`package.json`, new release tag and signing proof
must agree exactly. Build publishes stable `X.Y.Z` tags; a GitHub release
display title cannot repair a prefixed or otherwise incompatible tag.
This component release rule is not a native 4D plug-in tag convention.

The official [Follow 4D version guide](https://blog.4d.com/follow-4d-version-a-smarter-way-to-manage-your-dependencies/)
describes a separate **host-version-aligned** rule: LTS tags `x.y.p` (e.g.
`20.2.3` for 4D 20.2) and R-release tags `xRy.p` (e.g. `20R3.2`).
An ordinary component release `0.1.0` does **not** imply Follow4D matching or
host compatibility; select an ordinary tag/version rule instead.
This SemVer pipeline does not implement R-release tag publication and rejects
`20R3.2`. Host-aligned distribution requires an explicit versioning/compatibility
contract, not just removing `v` or changing the release title.

Existing published `vX.Y.Z` tags/releases are left intact. The planner reads
legacy stable tags alongside prefix-free stable tags to avoid version
downgrades, but emits only prefix-free new tags for newly accepted builds.
There is no automatic aliasing, retagging or reuse of old acceptance/signing
proofs. Consumers pinned to old tags must be migrated explicitly. Upstream
Actions versions and historical external release links are unchanged.

## Build, validate and release

For read-only JSON configuration/platform/tool inspection and local orchestration:

```sh
python3 scripts/doctor.py --root .
python3 scripts/doctor.py --root . --tool4d /path/to/tool4d
python3 scripts/accept_local.py --root . --repository OWNER/REPOSITORY \
  --tool4d /path/to/tool4d
```

Read the scripts' `--help` and [AGENTS.md](AGENTS.md) for prerequisites/stages.
`accept_local.py` invokes existing builds/assembly/source-host/compile/pack and
compiled-host checks, records `build/acceptance.json` and, when packing succeeds,
produces `dist/REPOSITORY.zip`. Optional `--cross` produces nonnative **Go-only**
artifacts; Rust/C++ cross mode is explicitly unsupported. Cross-building is not
native execution evidence. Report `not_run` separately from `passed`: even a
successful Apple Silicon compiled-host run is not full release readiness.
With `--cross` on Apple Silicon, Intel CLI vectors may also run through available
Rosetta, recorded separately from native execution. Report the actual local
toolchain (Go 1.25.1 observed), not the CI pin (Go 1.26.10).

For **Go on native macOS**, the explicit three-target artifact example is:

```sh
python3 scripts/accept_local.py --root . --repository OWNER/REPOSITORY \
  --tool4d /path/to/tool4d --cross
```

Without `--cross`, assembly still needs current artifacts and
`build-manifest.json` files for **all three targets**. For Rust/C++, restore
executables/manifests from same-commit native CI into `build/<target>/`; unsupported
cross mode is not a substitute. Manifests bind source/config/package inputs,
Git commit and binary hash; assembly rejects missing/stale/mixed artifacts.
Acceptance uses strict `passed` / `failed` / `not_run` statuses and separate
CLI build, native CLI test and Rosetta steps. Source/compiled host evidence is
preserved in `build/source-host-status.json` and `build/compiled-host-status.json`,
alongside `build/compile-status.json` and `build/acceptance.json`.
Successful local completion still reports `result:"partial"`,
`finished:true`, `release_ready:false`; failures save unfinished failed evidence.
macOS system-library checks do not inspect Windows native DLL/runtime dependencies.
The stable final pair is `dist/REPOSITORY.zip` and
`dist/REPOSITORY.acceptance.json` (ZIP SHA256, actual tool versions and embedded
host evidence). Copy both before disposing of a temporary worktree. The latest
attempt, including failures, remains in `build/acceptance.json`.

```sh
python3 -m unittest discover -s tests -v
python3 scripts/generate_icons.py --check
python3 scripts/build_cli.py --target macos-arm64
```

Use your native target: `macos-x64`, `macos-arm64`, `windows-x64`.
CI builds/tests only the selected language in native hosted jobs, uploads
same-commit binaries and combines macOS slices using `lipo`.
CI executable artifacts are **not compiled component releases**.
Architecture verification puts the file first and checks one architecture per
call (`lipo <universal-file> -verify_arch x86_64`, then `arm64`): macOS 27
`lipo` rejects several architectures after `-verify_arch`. Do not put the
filename after the architecture list or mix resources from different source
revisions.

### Real 4D tooling and configuration

[tool4d](https://developer.4d.com/docs/20/Admin/cli#tool4d) is the official **free
standalone headless tool** used by the reference component pipelines. This flow
does not require a license/serial secret. Full IDE, Server and merged applications
have separate vendor licensing. Never bundle tool4d into the MIT component.

Hosted configuration belongs in the **generated repository** under
**Settings → Secrets and variables → Actions → Variables → New repository variable**,
separate from the private secrets documented below. Template creation
does not inherit these variables. Only the hosted 4D opt-in is required; the
approved public compiler pin is already in `package.json.tool`.

| Variable | Value |
| --- | --- |
| `FOURD_ENABLED` | `true` to enable vendor tool download/use; mandatory for release |
| `TOOL4D_URL` | Optional paired override: `https://resources-download.4d.com/release/20.x/20.7/101905/mac/tool4d_arm64.tar.xz` (observed macOS ARM64 build) |
| `TOOL4D_SHA256` | Optional paired override: `40a5d177a4f73165f52abf6ec8000249d81411c41353ccf258cece8e74639261`; verify the approved archive hash out of band |

Supply URL/hash overrides together or neither; incomplete pairs fail.
GitHub automatically supplies `GITHUB_TOKEN`; only Bump version's source commit
and Build's publication jobs receive `contents: write`. Do not register it or a
personal token as another secret. Repository rules must permit the workflow bot's
non-force version commit to the explicitly selected branch; a protected-branch
rejection stops Bump version without bypassing those rules.
None of these variables or the automatic token enables signing.

Reference URL form:
`https://resources-download.4d.com/release/20.x/20.7/BUILD/mac/tool4d_arm64.tar.xz`.
`latest` is discovery-only/mutable and rejected by the downloader; checksum
mismatch fails. The fixed **20.7 build 101905** archive was downloaded and used
locally, SHA256
`40a5d177a4f73165f52abf6ec8000249d81411c41353ccf258cece8e74639261`.
The pin is public versioned metadata in `package.json.tool`, not a credential.
This archive is macOS ARM64 only, not a native Intel/Windows runtime.
Local download checks native host compatibility plus safe extraction:
The fixed vendor URL currently redirects to the official `builds2.4d.com`
CDN. Every redirect is checked before following: only the exact vendor hosts
over HTTPS/default TLS port, without URL credentials, are permitted. Expiring
CDN query parameters are transport details, not user-configurable compiler pins;
the archive must still match the approved SHA256 before extraction.

```sh
python3 scripts/ci_config.py download-tool4d
```

No URL/hash variables are needed for that default. A complete explicit CLI pair
overrides a complete environment-variable pair, which overrides the manifest.
For an approved alternate pin only:

```sh
python3 scripts/ci_config.py download-tool4d --root . \
  --url https://resources-download.4d.com/release/20.x/20.7/101905/mac/tool4d_arm64.tar.xz \
  --sha256 40a5d177a4f73165f52abf6ec8000249d81411c41353ccf258cece8e74639261
```

No imagined setup action or unpinned external compiler is used.

```sh
python3 scripts/test_4d.py --tool4d /path/to/tool4d
python3 scripts/compile_component.py --tool4d /path/to/tool4d
python3 scripts/package_component.py --repository OWNER/REPOSITORY \
  --tag 0.1.0 --unpack-test
python3 scripts/test_4d.py --tool4d /path/to/tool4d \
  --component build/release-test/REPOSITORY.4dbase
```

The driver runs real `Compile project` for `x86_64_generic` and
`arm64_macOS_lib`, requiring a **fresh successful JSON result**. Errors or absent
results fail even when tool4d exits zero. It cleans generated DerivedData before
recompile (stale compiled projects can otherwise be treated as sourceless).
Native Libraries and CompiledCode are required, not source-shaped substitutes.
The compile marker binds inputs with `input_sha256` and generated
DerivedData/Libraries with `output_sha256`, rejecting changed outputs at packaging.

Bump version synchronizes source version metadata in a separate source-only
commit. Build derives the stable version from synchronized source metadata at
the immutable dispatch `github.sha` on main and builds all CLI targets from that
exact full SHA. It never bumps the version or commits source. It compiles after
Resources assembly, packs `REPOSITORY.zip`,
and **loads the unpacked compiled package in a real 4D host before publishing**.
Uninitialized/misnamed projects, missing tool/binary/library, failed compile or
failed host test fail closed. Only after downloaded assets pass verification
does it create the prefix-free `<version>` tag and the GitHub release. Built-in `GITHUB_TOKEN`
performs the separately authorized source commit and final tag/release operations;
no personal token is needed.

```text
REPOSITORY.zip
  REPOSITORY.4dbase/
    REPOSITORY.4DZ                     standard ZIP: Project metadata + CompiledCode
    Libraries/lib4d-arm64.dylib        OUTSIDE .4DZ
    Resources/bin/macOS/CLI            universal, executable ZIP mode
    Resources/bin/Windows/CLI.exe      x64
    Resources/licenses/LICENSE        redistribution notice included
    Resources/logo.* + en.lproj/...
    Documentation/Classes/...
```

Packed `.4DZ` excludes `.4dm` Classes/Methods source. ZIP order/timestamps/modes
are deterministic; serviced native compiler outputs need not be bit-identical.
Explicit nested directory ZIP records are required: omitting them caused a real
tool4d compiled-component loader crash, despite producing a generally valid ZIP.
`Libraries/` here contains compiler-generated component support, not a private
4D plug-in backend. Bundling CLI dependencies does not authorize component-private
plug-in loading or replace host plug-in installation.

### Run workflows manually

After this workflow version is merged to the **default branch**, open
**Actions → CI → Run workflow** and choose a branch for validation.
Hosted 4D remains opt-in through `FOURD_ENABLED`; a CLI-only green run does not
prove compilation or host loading.
When `FOURD_ENABLED=true`, an initialized branch/PR/manual CI run also builds
the actual compiled component and tests its unpacked ZIP. Download
**Artifacts → compiled-component** from the completed run: it contains
`REPOSITORY.zip` and adjacent `REPOSITORY.acceptance.json`, retained for 30 days.
The evidence binds the ZIP SHA256/size, source revision, all three native build
manifests, actual tool4d identity and source/compiler/final compiled-host reports.
**component-acceptance-diagnostics** retains completed stages or failure details;
failed acceptance does not upload an accepted component. This inspection path
creates neither a tag nor a GitHub release and uses no Apple credentials.
Intel/Windows **4D**, installed-release downloads and signing remain separate
checks; hosted native CLI execution is not native 4D execution.

The same non-publishing stage can be invoked after restoring same-revision
native binaries and `build-manifest.json` files under `build/<target>/`:

```sh
python3 scripts/accept_hosted.py --root . --repository OWNER/REPOSITORY \
  --tool4d .tools/tool4d.app/Contents/MacOS/tool4d
```

It requires `execution:"passed"` in each verified native manifest, reassembles
resources, source-tests, compiles, packs and compiled-host-tests before saving
stable evidence. Cross-only manifests are not hosted native evidence.

There are three workflows: nonpublishing **CI** (`ci.yml`) and two manual
release-facing actions, **Bump version** (`bump-version.yml`) and **Build**
(`build.yml`). They deliberately separate source version changes from publication.

Open **Actions → Bump version → Run workflow**, explicitly select the branch
to receive the commit, and choose **mode**: **patch** (default), **minor** or
**major**. Bump version is not main-only. `scripts/release_source.py bump`
validates immutable dispatch SHA, clean checkout and all current version
surfaces before writes. The selected branch's current remote HEAD must exactly
equal that dispatch SHA; if it moved, Bump fails rather than switching revisions.
It stages bounded surfaces, commits only synchronized source metadata and
non-force pushes only the selected dispatch branch. It creates no tags, builds,
releases or workflow dispatch and does not automatically start Build.
Its `next_version` call uses the greater of current authoritative source version
and the highest stable `X.Y.Z`/legacy `vX.Y.Z` history as its base (not tag dates;
prerelease and build-metadata tags are ignored). With no stable tag, it bumps
source alone: for `0.1.0`, patch gives `0.1.1`, minor `0.2.0`, major `1.0.0`.
Every successful Bump increments source; it never reuses an old retry candidate.
Malformed/inconsistent metadata or a proposed downgrade fails before committing.
The generic version helper updates package/template metadata, selected-language
version declarations, version contracts and current CLI/class documentation
without rewriting unrelated dependency or historical versions.

After that source version is on main, separately authorize
**Actions → Build → Run workflow** on **main**. It has no inputs: there is no version, tag, bump, mode or signing input.
Build checks out the immutable full `github.sha` selected at dispatch, not a
later branch HEAD, and derives stable prefix-free `X.Y.Z` from synchronized
source metadata. Before expensive reusable CI, `release_source.py` preflight
requires a main dispatch and checkout HEAD exactly equal to `github.sha`,
validates clean/exact source and all version surfaces using `bump_release.plan`
at that same version, requires source version to exceed stable published
`X.Y.Z`/legacy `vX.Y.Z` history, and checks tag/release collisions and main
ancestry. Preflight refreshes remote-tracking refs but mutates no source or release.
Main may advance afterward, but Build's
source SHA remains the dispatch SHA, never the newer main HEAD; that SHA must
remain in main's history. Build retains main-only publication and passes the same full SHA to
reusable CI, acceptance and every assembly/compiler/signing/publication checkout.
All existing package, compiler, runtime, provenance and signing checks remain
mandatory; source version derivation never substitutes for artifact acceptance.
CI runs on branch pushes, PRs and manual requests, not tag pushes; the bot's
`GITHUB_TOKEN` source-version commit does not trigger a recursive CI run. Build calls CI
explicitly and performs mandatory 4D acceptance separately, without duplicating
CI's optional compiled-package inspection.
Signing policy is read from that immutable dispatch SHA; there is no manual override.
Do not dispatch publication or create tags without approval. Merely opening
this PR does not make the new **Run workflow** button available in the default
template; the workflow file must first merge.

### Optional signing/notarization

**Unsigned is the default; signing is implemented and opt-in.**
`release-policy.json` has `schema:1` and an initially empty
`apple_notarized_versions` array. To require signing for a component release,
commit its exact intended version (without `v`) before running Build:

```json
{"schema":1,"apple_notarized_versions":["0.1.0"]}
```

The policy is independent of repository, namespace, CLI and selected language.
Initialization preserves it. A missing policy or an unlisted version is
unsigned; malformed policy fails closed. To sign every version without editing
the policy per release, set the list to exactly `["*"]` (it cannot be mixed with
versions). The policy gate accesses no
secrets and emits `apple_signing`; only its signed branch receives the
credentials below. Unsigned CI/local acceptance and unsigned publication do not consume
them, but complete workflow setup still requires all six names.
Registering credentials alone does not change the policy.

Follow the canonical [user-owned credential setup and reuse guide](AGENTS.md#user-owned-credential-setup-and-reuse)
before configuring signed releases. It includes the bundled
[user-run helper](scripts/set-release-secrets.sh), reuse of the existing macOS
login Keychain service, first-time setup/replacement and troubleshooting.
The helper uploads the six required secrets; the signing identity is read
from the imported certificate, so `CODESIGN_APPLE_ID` is optional. Agents never execute the helper
or read/set credential values. Secret setup does not authorize publication.

In the **newly generated repository**, register private credentials under
**Settings → Secrets and variables → Actions → Secrets → New repository secret**.
GitHub's **Use this template does not inherit secrets or repository variables**.
Never put credentials, exported certificates, private keys or account passwords
in source, `package.json`, workflow YAML, logs or a pull request.

| Repository Actions secret | Exact value/type |
| --- | --- |
| `APPLE_DEVELOPER_ID_CERTIFICATE` | Base64 encoding of an exported **Developer ID Application `.p12` containing the private key**, not just a public `.cer`, PEM certificate or its filename. Export the signing identity and private key together from Keychain Access. |
| `APPLE_DEVELOPER_ID_CERTIFICATE_PASSWORD` | The password chosen when exporting that `.p12`; not the Apple Account password or temporary keychain password. |
| `KEYCHAIN_PASSWORD` | An arbitrary strong, randomly generated password for the workflow's temporary keychain. It need not match any account password. |
| `NOTARYTOOL_APPLE_ID` | The Apple Account **email address** authorized to notarize for the Developer team. |
| `NOTARYTOOL_TEAM_ID` | The Apple Developer **Team ID** associated with the signing identity and notarization account. |
| `NOTARYTOOL_PASSWORD` | An Apple **app-specific password** generated for notarization; **not** the ordinary Apple Account login password. |
| `CODESIGN_APPLE_ID` | **Optional.** Not needed: the signing identity is read from the temporary keychain that holds the imported `.p12`, which must contain exactly one Developer ID Application identity whose team is `NOTARYTOOL_TEAM_ID`. If set, it pins that identity and the release fails when they differ. Value: the full identity, such as `Developer ID Application: Organization (TEAMID)`, or its SHA-1 fingerprint. **Not an email address.** |

Keep public build configuration separate under **Actions → Variables**:
`FOURD_ENABLED=true` is the intentional hosted 4D opt-in. The approved public
tool4d build and archive SHA256 are already pinned in `package.json.tool`;
`TOOL4D_URL` and `TOOL4D_SHA256` are **optional paired overrides**, not required
secrets. Supply both or neither; incomplete/invalid overrides fail.
GitHub supplies `GITHUB_TOKEN` automatically; only Bump version's source commit
and Build's publication jobs grant it `contents: write`. Do not register a
personal token for these workflows.

The implemented `scripts/sign_release.py` validates all credentials before
signing and requires the checkout to equal the resolved release SHA. It
reproduces the current unsigned ZIP from verified compilation inputs, then
signs an **isolated distribution copy** of the universal CLI and native Mach-O
Libraries with Developer ID, hardened runtime and timestamp verification.
It never edits the compiler marker or signs the original compiler outputs.
The helper signs a DMG, requires notarization JSON **Accepted**, staples and
validates that DMG, mounts the final container and repacks the dependency-manager
ZIP from its actual contents. Temporary keychain, certificate and owned mounts
are cleaned on success or failure. Windows Authenticode signing is available
for the bundled Windows CLI through the centrally controlled reusable workflow
`miyako/4d-windows-signing/.github/workflows/sign-windows.yml` pinned at
`64b109de5473650452815bffe045dc2006abfaf4`. It signs only the Windows `.exe`
inside the component; this template does not ship a `.4DX` plug-in. The
`release-policy.json` `windows_authenticode_versions` list defaults to empty
(unsigned); opting in requires central repository/workflow authorization first.
The shared central policy currently authorizes Shadow only, so this template is
not enrolled and must remain unsigned until explicitly added to that policy.
No per-repository Azure credentials are used.

The release stage source-tests, compiles, packages and tests the unsigned
component before signing, then unpacks the **final ZIP** and requires actual
compiled-host acceptance again. Both ZIP levels retain explicit nested
directories, executable modes, source stripping and external Libraries;
the `.4dbase` does not gain an application `Contents/` layout. The DMG is the
notarized/stapled container; bare executables and the ZIP itself are not stapled.
Signing timestamps/notarization are not bit-for-bit reproducibility promises.

Accepted release artifacts contain `REPOSITORY.zip`,
`REPOSITORY.acceptance.json`, and in signed mode `REPOSITORY.dmg` plus
`REPOSITORY-signing.json`; Windows-signing evidence is bound into the Windows
build manifest and adjacent acceptance report. The Build workflow stages the
native Windows CLI, calls the pinned central signer with the uploaded
artifact ID/digest, rechecks both artifact digests against GitHub's repository,
run, revision and expiry metadata, then validates central evidence and the
Authenticode signature,
then passes the signed executable through the unchanged component compile,
package and compiled-host gates. The acceptance report binds all asset hashes/sizes,
source revision, native manifests, compiler provenance, unsigned host and exact
final compiled-host results. Publication verifies the downloaded artifact set
again, including the final ZIP's Windows executable against its native build
manifest, and refuses missing, modified, mixed-revision or unvalidated assets.
Download the ZIP for Dependency manager/manual `.4dbase` installation, or mount
the signed DMG for the same component payload. Preserve both evidence JSON files
with the artifacts. Native Intel/Windows 4D, installed-release downloads and
signing validation on other destinations remain separate observations.
Gatekeeper/quarantine can block unsigned downloads; no runtime trust bypass or
silent unsigned fallback is supplied.

### Lifecycle checklist

Create the destination with **Use this template**, initialize its exact name and
one selected language, then replace the feature/API/docs/CLI and host contracts.
Commit the feature, notices and pinned dependencies. Set the generated
repository's **FOURD_ENABLED=true** variable; complete the workflow/secret-name
setup gate above and report effective unsigned or signed policy separately.
Run **CI → Run workflow** to
inspect the compiled ZIP/evidence without publication. After approval, run
**Bump version → Run workflow**, explicitly selecting the destination branch
and patch/minor/major. It validates and commits synchronized source metadata
only; merge that commit to main if needed. Separately authorize
**Build → Run workflow** on **main**, with no inputs and signing from policy.
Build derives the version from synchronized source at immutable dispatch
`github.sha`, preflights source/collisions/main ancestry, and builds/tests that
same full SHA through CI, acceptance and publication. It creates the tag/release
only after final asset acceptance and all required gates pass. Download
the exact-name ZIP and evidence from the accepted GitHub release. Workflow
buttons require the workflow to exist on the default branch. The uninitialized
template itself remains nonreleasable.

If Build fails, source metadata remains unchanged and no tag or release is
created before final asset acceptance. An authorized Build retry can use the
same source version if no remote collision exists; it needs no further bump
and never fabricates build success or rolls back user commits.
If publication fails *after* creating the accepted tag, it is retained:
the workflow never deletes/replaces tags, clobbers an existing release or relies
on tag-push publication.
Inspect the retained evidence and resolve that publication failure explicitly.
Main may advance during builds, but the accepted commit must still be in main's
history before a new tag is created atomically through GitHub's refs API
(including rejection of an identical-SHA collision). Downloaded assets are rechecked
against accepted hashes/sizes, revision, native manifests, signing policy and
full host contracts before any tag creation; `gh release create --verify-tag`
then publishes only the literal validated asset list.

## Icons

The artwork is `assets/logo.png`, a **real 512×512 RGBA PNG**, and
`assets/logo.svg`, a reference-style **64×64 SVG embedding a PNG data URI**
whose decoded bytes equal `logo.png`. The convention is **PNG-in-SVG**, not the
reverse (verified across all three inspirations). The build copies both into
the component's `Resources/`.

```sh
python3 scripts/generate_icons.py
python3 scripts/generate_icons.py --check
```

Replace both files in `assets/` together, then run the first command (or any
build) to refresh the Resources copies; the second fails when they are stale.
The script validates the pair and rejects anything else. Never rename SVG to PNG.

## Remarks and validation limitations

The session API is asynchronous (one worker per session, one callbacks worker,
generation-bound control); one-shot helpers are synchronous with finite
timeouts. Model weights are not bundled or downloaded. Japanese and general
multilingual recognition are not promised: published TranscribePsy2 coverage is
European-language-only.

Observed locally on Apple Silicon (macOS 27, tool4d 20.7 build 101905): native
arm64 CLI unit/contract/real-model tests, source-mode host tests with and without
a real model, and actual 4D compilation. Not observed: Intel macOS and Windows
execution, the packaged compiled component (packaging requires same-commit
Windows and macOS x64 artifacts from native CI), dependency-manager install,
signing and notarization. The exact matrix is in
[docs/decisions.md](docs/decisions.md).

## Licensing and provenance

The component scaffold, CLI sources and tests are **MIT**: [LICENSE](LICENSE).
The CLI statically links third-party code whose notices ship in
[`Resources/licenses/`](component/Transcribepsy2/Resources/licenses/):
QVAC Parakeet engine (Apache-2.0, with its NOTICE), ggml (MIT), miniaudio and
dr_wav (public domain / MIT-0), pinned in `cli/CMakeLists.txt`. Windows builds
link the Microsoft static CRT; review its redistribution terms. macOS system
libraries and frameworks are not bundled. The TranscribePsy2 model weights are
Apache-2.0 with a stated research/educational intended use; they are not
redistributed here, and commercial redistribution needs legal review
([docs/models.md](docs/models.md)). This file-presence inventory is not a legal
audit. 4D/tool4d are separately licensed vendor tools.

Initialized from [miyako/4d-component-template](https://github.com/miyako/4d-component-template)
(MIT). Official references:
[dependency naming](https://developer.4d.com/docs/Project/components),
[Compile project](https://developer.4d.com/docs/commands/compile-project),
[SystemWorker](https://developer.4d.com/docs/API/SystemWorkerClass) and
[error handling](https://developer.4d.com/docs/20/Concepts/error-handling).
