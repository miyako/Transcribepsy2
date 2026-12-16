// Engine-free unit tests: JSON, protocol framing, option validation and
// segmentation. Registered with CTest; scripts/build_cli.py runs them natively.
#include "json.h"
#include "options.h"
#include "protocol.h"
#include "segmenter.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                             \
        }                                                                           \
    } while (0)

bool contains(const std::string & s, const std::string & part) { return s.find(part) != std::string::npos; }

void test_utf8_and_escape() {
    CHECK(tp2::valid_utf8("plain"));
    CHECK(tp2::valid_utf8("世界 café 😀"));
    CHECK(!tp2::valid_utf8("\xc3"));           // truncated
    CHECK(!tp2::valid_utf8("\xc0\xaf"));       // overlong
    CHECK(!tp2::valid_utf8("\xed\xa0\x80"));   // surrogate
    CHECK(tp2::json_string("a\"b\\c\n\x01") == "\"a\\\"b\\\\c\\n\\u0001\"");
    CHECK(tp2::json_string("日本語") == "\"日本語\"");
}

void test_json_parse() {
    tp2::JsonValue v;
    std::string e;
    CHECK(tp2::parse_json("{\"cmd\":\"stop\"}", v, e));
    CHECK(v.find("cmd") && v.find("cmd")->string == "stop");
    CHECK(tp2::parse_json(" {\"cmd\" : \"pa\\u0075se\", \"n\": [1, 2.5e3, true, null]} ", v, e));
    CHECK(v.find("cmd")->string == "pause");
    CHECK(v.find("n")->array.size() == 4);
    CHECK(tp2::parse_json("\"\\ud83d\\ude00\"", v, e) && v.string == "😀");
    CHECK(!tp2::parse_json("{\"cmd\":\"stop\"", v, e));
    CHECK(!tp2::parse_json("{\"cmd\":\"stop\"} x", v, e));
    CHECK(contains(e, "trailing data"));
    CHECK(!tp2::parse_json("{\"a\":1,\"a\":2}", v, e));
    CHECK(!tp2::parse_json("\"\\ud83d\"", v, e));
    CHECK(!tp2::parse_json("01", v, e));
    CHECK(!tp2::parse_json("{'cmd':'stop'}", v, e));
    CHECK(!tp2::parse_json("\"\xff\"", v, e));
    std::string deep(40, '[');
    deep += std::string(40, ']');
    CHECK(!tp2::parse_json(deep, v, e));
}

void test_frame() {
    tp2::Frame f("final");
    f.str("id", "utt-1").integer("t0", 1200).boolean("isFinal", true).null("x").real("r", 0.12345, 2);
    CHECK(f.finish(7, "") == "{\"protocol\":1,\"kind\":\"final\",\"seq\":7,\"id\":\"utt-1\",\"t0\":1200,"
                             "\"isFinal\":true,\"x\":null,\"r\":0.12}\n");
    CHECK(f.finish(8, "s1") ==
          "{\"protocol\":1,\"kind\":\"final\",\"seq\":8,\"session\":\"s1\",\"id\":\"utt-1\",\"t0\":1200,"
          "\"isFinal\":true,\"x\":null,\"r\":0.12}\n");
    tp2::Frame nan("stats");
    nan.real("rtf", std::nan(""));
    CHECK(contains(nan.finish(1, ""), "\"rtf\":null"));
    CHECK(tp2::exit_code_for("invalid_arguments") == 2);
    CHECK(tp2::exit_code_for("model_not_found") == 3);
    CHECK(tp2::exit_code_for("device_not_found") == 4);
    CHECK(tp2::exit_code_for("inference_failed") == 5);
}

void test_emitter_oversize() {
    std::FILE * out = std::tmpfile();
    std::FILE * err = std::tmpfile();
    auto & em = tp2::Emitter::instance();
    em.redirect(out, err);
    em.emit(tp2::Frame("final").str("text", std::string(300 * 1024, 'a')));
    em.emit(tp2::Frame("status").str("state", "listening"));
    std::fflush(out);
    std::rewind(out);
    std::string text;
    char buf[4096];
    std::size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, out)) > 0) text.append(buf, n);
    CHECK(text.size() < 1024);
    CHECK(contains(text, "\"code\":\"frame_too_large\""));
    CHECK(contains(text, "\"seq\":2,\"state\":\"listening\""));
    em.redirect(stdout, stderr);
    std::fclose(out);
    std::fclose(err);
}

bool parse(std::vector<std::string> args, tp2::Command & c, std::string & e) {
    args.insert(args.begin(), "transcribepsy2-cli");
    return tp2::parse_command(args, c, e);
}

void test_options() {
    tp2::Command c;
    std::string e;
    CHECK(parse({"--version"}, c, e) && c.name == "version");
    CHECK(!parse({"--version", "x"}, c, e));
    CHECK(!parse({}, c, e));
    CHECK(!parse({"greet"}, c, e) && contains(e, "\"greet\""));
    CHECK(!parse({"serve"}, c, e) && contains(e, "--model"));
    CHECK(parse({"serve", "--model", "/m.gguf"}, c, e));
    CHECK(c.serve.source == "mic" && c.engine.language == "auto" && c.engine.prewarm);
    CHECK(c.serve.vad.partial_ms == 700 && c.serve.vad.silence_ms == 600);
    CHECK(parse({"serve", "--model", "/a b/ü.gguf", "--source", "file", "--file", "/x.wav", "--file-pace", "fast",
                 "--partial-interval-ms", "0", "--vad-threshold-db", "-50.5", "--no-prewarm", "--session", "abc-1"},
                c, e));
    CHECK(c.engine.model == "/a b/ü.gguf" && c.serve.file_pace == "fast" && c.serve.vad.partial_ms == 0);
    CHECK(std::fabs(c.serve.vad.threshold_db + 50.5f) < 1e-4 && !c.engine.prewarm && c.serve.session == "abc-1");
    CHECK(!parse({"serve", "--model", "m", "--language", "ja"}, c, e) && contains(e, "--language") &&
          contains(e, "\"ja\""));
    CHECK(!parse({"serve", "--model", "m", "--threads", "x"}, c, e) && contains(e, "--threads") && contains(e, "\"x\""));
    CHECK(!parse({"serve", "--model", "m", "--threads", "999"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--model", "n"}, c, e) && contains(e, "more than once"));
    CHECK(!parse({"serve", "--model", "m", "--source", "file"}, c, e) && contains(e, "--file"));
    CHECK(!parse({"serve", "--model", "m", "--file", "x"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--source", "stdin", "--device", "x"}, c, e));
    CHECK(parse({"serve", "--model", "m", "--source", "stdin", "--pcm-format", "f32le"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--pcm-format", "f32le"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--partial-interval-ms", "50"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--session", "bad id"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--min-utterance-ms", "3000", "--max-utterance-ms", "2000"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--max-queue-ms", "5000"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--backend", "tpu"}, c, e) && contains(e, "--backend"));
    CHECK(!parse({"serve", "--model", "m", "--wav", "x"}, c, e));
    CHECK(!parse({"serve", "--model", "m", "--vad-threshold-db", "nan"}, c, e));
    CHECK(parse({"transcribe", "--model", "m", "--wav", "w.wav"}, c, e) && c.wav == "w.wav" && !c.engine.prewarm);
    CHECK(!parse({"transcribe", "--model", "m"}, c, e) && contains(e, "--wav"));
    CHECK(parse({"permission", "--request"}, c, e) && c.request);
    CHECK(!parse({"permission", "--model", "m"}, c, e));
    CHECK(parse({"devices"}, c, e));
    CHECK(!parse({"devices", "extra"}, c, e));
    CHECK(!parse({"check", "--model", "m", "--log-level", "loud"}, c, e));
    CHECK(!parse({"serve", "--model", std::string("\xff")}, c, e) && contains(e, "UTF-8"));
}

std::vector<float> tone(std::size_t samples, float amplitude) {
    std::vector<float> v(samples);
    for (std::size_t i = 0; i < samples; ++i)
        v[i] = amplitude * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 220.0 * static_cast<double>(i) / 16000.0));
    return v;
}

struct Run {
    std::vector<tp2::Segmenter::Action> actions;
    std::vector<std::uint64_t> starts;
};

void feed(tp2::Segmenter & s, const std::vector<float> & audio, Run & run) {
    for (std::size_t i = 0; i + 320 <= audio.size(); i += 320) {
        const auto a = s.feed(audio.data() + i, 320);
        if (a != tp2::Segmenter::Action::None) {
            run.actions.push_back(a);
            run.starts.push_back(s.utterance_start());
            if (a == tp2::Segmenter::Action::Final) s.commit_final();
        }
    }
}

void test_segmenter() {
    using A = tp2::Segmenter::Action;
    tp2::SegmenterOptions o;  // defaults: 200 ms onset, 600 ms hangover, 700 ms partials
    {
        tp2::Segmenter s(o);
        Run r;
        feed(s, tone(16000, 0.0001f), r);  // 1 s near silence
        feed(s, tone(32000, 0.3f), r);     // 2 s speech
        feed(s, tone(16000, 0.0001f), r);  // 1 s silence
        CHECK(!r.actions.empty() && r.actions.front() == A::SpeechStart);
        CHECK(r.actions.back() == A::Final);
        int partials = 0;
        for (auto a : r.actions) partials += a == A::Partial;
        CHECK(partials >= 2);
        // Onset needs 200 ms of voice; pre-roll reaches back 300 ms before it.
        CHECK(r.starts.front() >= 16000 - 16000 * 3 / 10 - 320 && r.starts.front() <= 16000);
        CHECK(s.utterance_id() == 1);
        CHECK(s.clock() == 64000);
        CHECK(!s.in_speech());
    }
    {
        tp2::SegmenterOptions m = o;
        m.max_utterance_ms = 2000;
        m.partial_ms = 0;
        tp2::Segmenter s(m);
        Run r;
        feed(s, tone(16000 * 5, 0.3f), r);  // continuous speech, 5 s
        int finals = 0;
        for (auto a : r.actions) {
            finals += a == A::Final;
            CHECK(a != A::Partial);
        }
        CHECK(finals >= 2);
        CHECK(s.in_speech());       // forced cuts keep speech open under a new id
        CHECK(s.utterance_id() == static_cast<std::uint64_t>(finals) + 1);
        CHECK(s.flush());
        CHECK(s.end_reason() == tp2::Segmenter::EndReason::Flush);
        s.commit_final();
        CHECK(!s.flush());
    }
    {
        tp2::Segmenter s(o);
        s.skip(16000);
        CHECK(s.clock() == 16000);
        Run r;
        feed(s, tone(16000, 0.3f), r);
        CHECK(!r.starts.empty() && r.starts.front() >= 16000);
    }
}

}  // namespace

int main() {
    test_utf8_and_escape();
    test_json_parse();
    test_frame();
    test_emitter_oversize();
    test_options();
    test_segmenter();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("all unit tests passed");
    return 0;
}
