"""transcribepsy2-cli contract tests.

Model-free tests always run when the C++ toolchain is available. Model tests
run when a TranscribePsy2 GGUF is available (TRANSCRIBEPSY2_MODEL, or the
git-ignored .models/transcribepsy2-250m-eu-sub-q8_0.gguf) and speech fixtures
can be synthesized with the macOS `say` command; otherwise they are skipped,
which is not evidence that they pass.
"""
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import wave


ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MODEL = ROOT / ".models" / "transcribepsy2-250m-eu-sub-q8_0.gguf"


def error_frame(code, message):
    return (json.dumps({"protocol": 1, "kind": "error", "seq": 1, "code": code, "message": message, "fatal": True},
                       ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


def diagnostic(code, message):
    return ("transcribepsy2-cli: error: " + code + ": " + message + "\n").encode("utf-8")


def frames(stdout):
    """Every stdout line must be one LF-terminated JSON object with protocol 1."""
    text = stdout.decode("utf-8")
    assert text.endswith("\n"), "stdout must end with LF"
    result = [json.loads(line) for line in text[:-1].split("\n")]
    for frame in result:
        assert isinstance(frame, dict) and frame.get("protocol") == 1, frame
    seqs = [frame["seq"] for frame in result if "seq" in frame]
    assert seqs == sorted(set(seqs)), "seq must be strictly increasing"
    return result


class CppCLI(unittest.TestCase):
    language = "cpp"

    @classmethod
    def setUpClass(cls):
        selected = os.environ.get("TEST_CLI_LANGUAGE")
        if selected not in (None, "none", "go", "rust", "cpp"):
            raise RuntimeError("TEST_CLI_LANGUAGE must be none, go, rust, or cpp")
        if selected == "none":
            raise unittest.SkipTest("CLI toolchains disabled by TEST_CLI_LANGUAGE=none")
        config = json.loads((ROOT / "template.json").read_text(encoding="utf-8"))
        if config.get("language") != cls.language:
            raise RuntimeError("template.json must configure the cpp CLI")
        if selected not in (None, cls.language):
            raise RuntimeError("TEST_CLI_LANGUAGE selects " + selected + " but template.json configures cpp")
        if shutil.which("cmake") is None:
            if selected is not None:
                raise RuntimeError("selected cpp toolchain unavailable: cmake")
            raise unittest.SkipTest("unavailable toolchain: cmake")

        # Persistent build directory: the pinned engine and ggml are large, and
        # FetchContent verifies their archives by SHA-256 on first configure.
        build = ROOT / "build" / "test-cli"
        commands = [
            ["cmake", "-S", str(ROOT / "cli"), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
             *(["-A", "x64"] if os.name == "nt" else [])],
            ["cmake", "--build", str(build), "--config", "Release", "--parallel"],
        ]
        for command in commands:
            result = subprocess.run(command, capture_output=True, timeout=3600)
            if result.returncode:
                raise RuntimeError("build failed: " + repr(command) + "\n"
                                   + result.stdout.decode("utf-8", errors="replace")[-4000:]
                                   + result.stderr.decode("utf-8", errors="replace")[-4000:])
        name = config["cli"] + (".exe" if os.name == "nt" else "")
        built = next(path for path in (build / name, build / "Release" / name) if path.exists())
        scratch = tempfile.TemporaryDirectory(prefix=".cli-test path ", dir=Path(__file__).parent)
        cls.addClassCleanup(scratch.cleanup)
        cls.scratch = Path(scratch.name)
        directory = cls.scratch / "executables with spaces"
        directory.mkdir()
        cls.executable = directory / name
        shutil.copy2(built, cls.executable)

    def run_cli(self, arguments, stdin=b"", timeout=60):
        return subprocess.run([os.fspath(self.executable), *arguments], input=stdin,
                              capture_output=True, timeout=timeout)

    def assert_result(self, arguments, status, stdout, stderr):
        result = self.run_cli(arguments)
        self.assertEqual(result.returncode, status)
        self.assertEqual(result.stdout, stdout)
        self.assertEqual(result.stderr, stderr)

    def assert_invalid(self, arguments, message):
        self.assert_result(arguments, 2, error_frame("invalid_arguments", message),
                           diagnostic("invalid_arguments", message))

    def test_version(self):
        self.assert_result(["--version"], 0, b'{"protocol":1,"version":"21.0.0"}\n', b"")

    def test_help(self):
        result = self.run_cli(["--help"])
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr, b"")
        self.assertIn(b"transcribepsy2-cli serve --model <gguf>", result.stdout)
        self.assertEqual(self.run_cli(["help"]).stdout, result.stdout)

    def test_permission_and_devices_are_protocol_frames(self):
        result = self.run_cli(["permission"])
        self.assertEqual(result.returncode, 0)
        frame, = frames(result.stdout)
        self.assertEqual(frame["kind"], "permission")
        self.assertIn(frame["microphone"], ("authorized", "denied", "restricted", "notDetermined", "unknown"))
        self.assertFalse(frame["requested"])
        result = self.run_cli(["devices"])
        self.assertIn(result.returncode, (0, 4))
        frame, = frames(result.stdout)
        if result.returncode == 0:
            self.assertEqual(frame["kind"], "devices")
            for device in frame["devices"]:
                self.assertEqual(set(device), {"id", "name", "kind", "isDefault"})
                self.assertEqual(device["kind"], "capture")
        else:
            self.assertEqual(frame["code"], "audio_unavailable")

    def test_invalid_arguments_name_the_field_and_value(self):
        cases = [
            ([], "a command is required; run --help"),
            ([""], 'unknown command ""; expected --version, --help, devices, permission, check, transcribe or serve'),
            (["GREET"], 'unknown command "GREET"; expected --version, --help, devices, permission, check, transcribe or serve'),
            (["--version", "extra"], '--version takes no further arguments, got "extra"'),
            (["serve"], "serve requires --model <path to a TranscribePsy2 GGUF>"),
            (["serve", "--model"], "--model requires a value"),
            (["serve", "--model", "m", "--model", "n"], "option --model was given more than once"),
            (["serve", "--model", "m", "--bogus", "1"], 'option "--bogus" is not valid for serve'),
            (["serve", "--model", "m", "--language", "ja"], '--language must be one of auto, en, other, got "ja"'),
            (["serve", "--model", "m", "--threads", "-1"], '--threads must be an integer from 0 to 256, got "-1"'),
            (["serve", "--model", "m", "--vad-threshold-db", "loud"],
             '--vad-threshold-db must be a number from -90 to 0, got "loud"'),
            (["serve", "--model", "m", "--partial-interval-ms", "50"],
             '--partial-interval-ms must be 0 (disabled) or at least 100, got "50"'),
            (["serve", "--model", "m", "--source", "speaker"],
             '--source must be one of file, mic, stdin, got "speaker"'),
            (["serve", "--model", "m", "--source", "stdin", "--device", "x"],
             '--device is only valid with --source mic, got --source "stdin"'),
            (["serve", "--model", "m", "--session", "has space"],
             '--session must be 1-64 characters of A-Z a-z 0-9 . _ -, got "has space"'),
            (["serve", "--model", "m", "--min-utterance-ms", "3000", "--max-utterance-ms", "2000"],
             "--min-utterance-ms (3000) must be less than --max-utterance-ms (2000)"),
            (["transcribe", "--model", "m"], "transcribe requires --wav <path to an audio file>"),
            (["permission", "--model", "m"], 'option "--model" is not valid for permission'),
            (["devices", "extra"], 'option "extra" is not valid for devices'),
        ]
        for arguments, message in cases:
            with self.subTest(arguments=arguments):
                self.assert_invalid(arguments, message)

    def test_model_validation_before_loading(self):
        missing = str(self.scratch / "missing dir" / '模型 "quoted" $(x).gguf')
        message = "--model " + json.dumps(missing, ensure_ascii=False) + " does not exist"
        self.assert_result(["check", "--model", missing], 3, error_frame("model_not_found", message),
                           diagnostic("model_not_found", message))
        not_gguf = self.scratch / "not a model.gguf"
        not_gguf.write_bytes(b"RIFF....")
        message = "--model " + json.dumps(str(not_gguf), ensure_ascii=False) + " is not a GGUF file"
        self.assert_result(["check", "--model", str(not_gguf)], 3, error_frame("unsupported_model", message),
                           diagnostic("unsupported_model", message))
        message = "--model " + json.dumps(str(self.scratch), ensure_ascii=False) + " is not a regular file"
        self.assert_result(["serve", "--model", str(self.scratch), "--session", "s"], 3,
                           b'{"protocol":1,"kind":"status","seq":1,"session":"s","state":"starting"}\n'
                           + error_frame("model_not_found", message).replace(
                               b'"seq":1,', b'"seq":2,"session":"s",'),
                           diagnostic("model_not_found", message))

    @unittest.skipUnless(os.name == "posix", "raw byte arguments require POSIX")
    def test_malformed_utf8(self):
        for value in (b"\x80", b"\xc0\xaf", b"\xed\xa0\x80", b"\xf4\x90\x80\x80", b"valid\xfe"):
            for arguments, index in (([b"serve", b"--model", value], 3), ([value], 1)):
                with self.subTest(arguments=arguments):
                    result = subprocess.run([os.fspath(self.executable), *arguments], capture_output=True)
                    message = "argument " + str(index) + " is not valid UTF-8"
                    self.assertEqual(result.returncode, 2)
                    self.assertEqual(result.stdout, error_frame("invalid_arguments", message))


def synthesize(directory):
    """Speech fixtures from macOS `say` (not committed; generated per run)."""
    if sys.platform != "darwin" or shutil.which("say") is None or shutil.which("afconvert") is None:
        return None
    texts = {"first": "We need to review the release before Friday.",
             "second": "Please schedule the meeting for next week."}
    pcm = {}
    for key, text in texts.items():
        aiff, wav = directory / (key + ".aiff"), directory / (key + ".wav")
        subprocess.run(["say", "-v", "Samantha", "-o", str(aiff), text], check=True, timeout=60)
        subprocess.run(["afconvert", "-f", "WAVE", "-d", "LEI16@16000", "-c", "1", str(aiff), str(wav)],
                       check=True, timeout=60)
        with wave.open(str(wav)) as reader:
            pcm[key] = reader.readframes(reader.getnframes())
    silence = b"\x00\x00" * 16000
    two = directory / "two utterances 日本.wav"
    with wave.open(str(two), "wb") as writer:
        writer.setnchannels(1)
        writer.setsampwidth(2)
        writer.setframerate(16000)
        writer.writeframes(silence[:16000] + pcm["first"] + silence + silence[:16000] + pcm["second"] + silence)
    return {"single": directory / "first.wav", "two": two,
            "pcm": silence[:16000] + pcm["first"] + silence + silence, "texts": texts}


class ModelTests(unittest.TestCase):
    """Real-model lifecycle tests (skipped without a model and speech fixtures)."""

    @classmethod
    def setUpClass(cls):
        model = Path(os.environ.get("TRANSCRIBEPSY2_MODEL", DEFAULT_MODEL))
        if os.environ.get("TEST_CLI_LANGUAGE") == "none" or not model.is_file():
            raise unittest.SkipTest("no TranscribePsy2 GGUF; set TRANSCRIBEPSY2_MODEL")
        CppCLI.setUpClass()
        cls.executable = CppCLI.executable
        cls.model = str(model)
        cls.fixtures = synthesize(CppCLI.scratch)
        if cls.fixtures is None:
            raise unittest.SkipTest("speech fixtures need macOS say/afconvert")

    @classmethod
    def tearDownClass(cls):
        CppCLI.doClassCleanups()

    def serve(self, extra, control=(), stdin_bytes=None, delay=0.0, timeout=120):
        process = subprocess.Popen([os.fspath(self.executable), "serve", "--model", self.model,
                                    "--session", "test-1", "--stats-interval-ms", "0", *extra],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)

        def feed():
            if stdin_bytes is not None:
                process.stdin.write(stdin_bytes)
            for line, wait in control:
                time.sleep(wait)
                process.stdin.write(line)
                process.stdin.flush()
            time.sleep(delay)
            try:
                process.stdin.close()
            except BrokenPipeError:
                pass  # the session already ended on its own (file or stdin EOF)
        # communicate() would close stdin at once, which the CLI treats as stop.
        output = {}
        readers = [threading.Thread(target=lambda key=key, stream=stream: output.__setitem__(key, stream.read()))
                   for key, stream in (("out", process.stdout), ("err", process.stderr))]
        writer = threading.Thread(target=feed)
        for thread in (*readers, writer):
            thread.start()
        try:
            process.wait(timeout=timeout)
        finally:
            if process.poll() is None:
                process.kill()
        for thread in (*readers, writer):
            thread.join(timeout=10)
        for stream in (process.stdout, process.stderr):
            stream.close()
        return process.returncode, frames(output["out"]), output["err"]

    def test_transcribe_file(self):
        result = subprocess.run([os.fspath(self.executable), "transcribe", "--model", self.model,
                                 "--wav", str(self.fixtures["single"])], capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        frame, = frames(result.stdout)
        self.assertEqual((frame["kind"], frame["id"], frame["isFinal"], frame["t0"]), ("final", "file", True, 0))
        self.assertEqual(frame["text"], self.fixtures["texts"]["first"])

    def test_check(self):
        result = subprocess.run([os.fspath(self.executable), "check", "--model", self.model],
                                capture_output=True, timeout=120)
        self.assertEqual(result.returncode, 0, result.stderr)
        frame, = frames(result.stdout)
        self.assertEqual((frame["kind"], frame["modelType"], frame["strategies"]), ("check", "tdt", ["vad-utterance"]))

    def test_language_routing_requires_eu_variant(self):
        result = subprocess.run([os.fspath(self.executable), "check", "--model", self.model, "--language", "en"],
                                capture_output=True, timeout=120)
        frame, = frames(result.stdout)
        if frame["kind"] == "error":
            self.assertEqual((result.returncode, frame["code"]), (2, "invalid_language"))
        else:
            self.assertEqual(result.returncode, 0)

    def test_serve_file_two_utterances(self):
        status, events, stderr = self.serve(["--source", "file", "--file", str(self.fixtures["two"]),
                                             "--file-pace", "fast"], delay=30)
        self.assertEqual(status, 0, stderr)
        kinds = [frame["kind"] for frame in events]
        self.assertEqual(kinds[:3], ["status", "ready", "status"])
        self.assertTrue(all(frame["session"] == "test-1" for frame in events))
        ready = events[1]
        self.assertEqual((ready["strategy"], ready["effectiveChunkMs"], ready["sampleRate"]), ("vad-utterance", None, 16000))
        finals = [frame for frame in events if frame["kind"] == "final"]
        self.assertEqual([frame["text"] for frame in finals],
                         [self.fixtures["texts"]["first"], self.fixtures["texts"]["second"]])
        self.assertEqual([frame["id"] for frame in finals], ["utt-1", "utt-2"])
        self.assertTrue(finals[0]["t1"] < finals[1]["t0"])
        started = [frame["id"] for frame in events if frame["kind"] == "speech" and frame["state"] == "started"]
        self.assertEqual(started, ["utt-1", "utt-2"])  # every started utterance gets exactly one final
        self.assertEqual(events[-1]["kind"], "stopped")
        self.assertEqual(events[-1]["reason"], "eof")
        self.assertEqual(events[-1]["utterances"], 2)

    def test_serve_controls(self):
        control = [(b'{"cmd":"get_stats"}\n', 0.5), (b"not json\n", 0.1), (b'{"cmd":"dance"}\n', 0.1),
                   (b'{"cmd":"pause"}\n', 0.1), (b'{"cmd":"resume"}\n', 0.3), (b'{"cmd":"flush"}\n', 0.1),
                   (b'{"cmd":"stop"}\n', 0.5)]
        status, events, _ = self.serve(["--source", "file", "--file", str(self.fixtures["two"])], control)
        self.assertEqual(status, 0)
        errors = [frame for frame in events if frame["kind"] == "error"]
        self.assertEqual([(frame["code"], frame["fatal"]) for frame in errors],
                         [("invalid_control", False), ("unknown_command", False)])
        self.assertIn('"dance"', errors[1]["message"])
        states = [frame["state"] for frame in events if frame["kind"] == "status"]
        self.assertEqual(states[:2], ["starting", "listening"])
        self.assertIn("paused", states)
        self.assertEqual(states[-2:], ["stopping", "stopped"])
        self.assertTrue(any(frame["kind"] == "stats" for frame in events))
        self.assertEqual(events[-1]["reason"], "requested")
        started = [frame["id"] for frame in events if frame["kind"] == "speech" and frame["state"] == "started"]
        finals = [frame["id"] for frame in events if frame["kind"] == "final"]
        self.assertEqual(started, finals)

    def test_serve_stdin_pcm(self):
        pcm = self.fixtures["pcm"]
        status, events, _ = self.serve(["--source", "stdin"], stdin_bytes=pcm)
        self.assertEqual(status, 0)
        finals = [frame["text"] for frame in events if frame["kind"] == "final"]
        self.assertEqual(finals, [self.fixtures["texts"]["first"]])
        floats = b"".join(struct.pack("<f", value / 32768.0)
                          for value in struct.unpack("<%dh" % (len(pcm) // 2), pcm))
        status, events, _ = self.serve(["--source", "stdin", "--pcm-format", "f32le"], stdin_bytes=floats + b"\x01")
        self.assertEqual(status, 0)
        self.assertEqual([frame["text"] for frame in events if frame["kind"] == "final"], finals)
        self.assertEqual([frame["code"] for frame in events if frame["kind"] == "warning"], ["pcm_truncated"])


if __name__ == "__main__":
    unittest.main()
