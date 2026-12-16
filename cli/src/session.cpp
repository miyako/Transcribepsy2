#include "session.h"

#include "audio.h"
#include "engine.h"
#include "json.h"
#include "protocol.h"
#include "segmenter.h"

#include <parakeet/engine.h>

#include <chrono>
#include <cstdio>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

namespace tp2 {

std::atomic<bool> g_signal_stop{false};

namespace {

constexpr std::size_t kMaxControlLine = 64 * 1024;

struct ControlMessage {
    enum class Kind { Command, Invalid, Eof } kind = Kind::Command;
    std::string cmd;      // Command
    std::string code;     // Invalid
    std::string message;  // Invalid
};

// Line-delimited JSON control commands on stdin (mic and file sources).
// Shared with a reader thread that may still be blocked in a read at exit, so
// it is reference-counted and never destroyed under the reader.
class ControlChannel {
public:
    void push(ControlMessage m) {
        std::lock_guard<std::mutex> lock(mu_);
        q_.push_back(std::move(m));
    }
    bool pop(ControlMessage & m) {
        std::lock_guard<std::mutex> lock(mu_);
        if (q_.empty()) return false;
        m = std::move(q_.front());
        q_.pop_front();
        return true;
    }

    static void read_loop(std::shared_ptr<ControlChannel> self) {
        std::string line;
        while (true) {
            line.clear();
            bool too_long = false;
            int c;
            while ((c = std::getchar()) != EOF && c != '\n') {
                if (line.size() < kMaxControlLine) line += static_cast<char>(c);
                else too_long = true;
            }
            if (c == EOF && line.empty()) break;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.find_first_not_of(" \t") == std::string::npos) {
                if (c == EOF) break;
                continue;
            }
            self->push(parse(line, too_long));
            if (c == EOF) break;
        }
        self->push({ControlMessage::Kind::Eof, {}, {}, {}});
    }

private:
    static ControlMessage parse(const std::string & line, bool too_long) {
        ControlMessage m;
        m.kind = ControlMessage::Kind::Invalid;
        m.code = "invalid_control";
        if (too_long) {
            m.message = "control line exceeds 65536 bytes";
            return m;
        }
        JsonValue v;
        std::string error;
        if (!parse_json(line, v, error)) {
            m.message = "control line is not valid JSON: " + error;
            return m;
        }
        const JsonValue * cmd = v.find("cmd");
        if (v.type != JsonValue::Type::Object || cmd == nullptr || cmd->type != JsonValue::Type::String) {
            m.message = "control line must be an object with a string \"cmd\"";
            return m;
        }
        static const char * const known[] = {"pause", "resume", "flush", "get_stats", "stop"};
        for (const char * k : known) {
            if (cmd->string == k) {
                m.kind = ControlMessage::Kind::Command;
                m.cmd = cmd->string;
                return m;
            }
        }
        m.code = "unknown_command";
        m.message = "unknown control command " + json_string(cmd->string) +
                    "; expected pause, resume, flush, get_stats or stop";
        return m;
    }

    std::mutex mu_;
    std::deque<ControlMessage> q_;
};

std::string generate_session_id() {
    std::random_device rd;
    std::mt19937_64 gen((static_cast<std::uint64_t>(rd()) << 32) ^ rd() ^
                        static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx%016llx", static_cast<unsigned long long>(gen()),
                  static_cast<unsigned long long>(gen()));
    return buf;
}

long long to_ms(std::uint64_t samples) { return static_cast<long long>(samples * 1000 / kSampleRate); }

const char * reason_name(Segmenter::EndReason r) {
    switch (r) {
        case Segmenter::EndReason::Silence: return "silence";
        case Segmenter::EndReason::MaxLength: return "max_length";
        case Segmenter::EndReason::Flush: return "flush";
    }
    return "flush";
}

class Session {
public:
    Session(const Command & c, std::string version) : cmd_(c), version_(std::move(version)), seg_(c.serve.vad, kSampleRate) {}

    int run() {
        auto & out = Emitter::instance();
        const auto & s = cmd_.serve;
        out.emit(Frame("status").str("state", "starting"));

        std::string code, message;
        if (!load_engine(cmd_.engine, static_cast<float>(s.vad.max_utterance_ms) / 1000.0f, engine_, code, message)) {
            out.error(code, message, true);
            return exit_code_for(code);
        }
        if (!engine_.fits)
            out.warning("insufficient_memory", "memory-fit projection failed on " + engine_.device_name + ": " +
                                                   engine_.fit_reason + " (pass --require-fit to make this fatal)");
        if (engine_.backend_fallback)
            out.warning("backend_fallback", "requested backend \"" + cmd_.engine.backend + "\", effective backend \"" +
                                                engine_.backend + "\": " +
                                                (engine_.fallback_reason.empty() ? std::string("the model could not run on the GPU")
                                                                                 : engine_.fallback_reason));

        SourceOptions so;
        so.kind = s.source;
        so.device = s.device;
        so.file = s.file;
        so.realtime = s.file_pace == "realtime";
        so.pcm_format = s.pcm_format;
        queue_ = std::make_unique<AudioQueue>(static_cast<std::size_t>(s.max_queue_ms) * kSampleRate / 1000,
                                              /*drop_oldest=*/s.source == "mic");
        source_ = make_source(so, *queue_);
        if (!source_->start(code, message)) {
            out.error(code, message, true);
            return exit_code_for(code);
        }
        if (s.source != "stdin") {
            control_ = std::make_shared<ControlChannel>();
            std::thread(ControlChannel::read_loop, control_).detach();
        }

        const auto & v = s.vad;
        std::string vad = "{\"mode\":\"energy\",\"thresholdDb\":" + fmt(v.threshold_db) +
                          ",\"marginDb\":" + fmt(v.margin_db) + ",\"hangoverMs\":" + std::to_string(v.silence_ms) +
                          ",\"preRollMs\":" + std::to_string(v.pre_roll_ms) +
                          ",\"minUtteranceMs\":" + std::to_string(v.min_speech_ms) +
                          ",\"maxUtteranceMs\":" + std::to_string(v.max_utterance_ms) + "}";
        Frame ready("ready");
        ready.str("version", version_)
            .str("model", cmd_.engine.model)
            .str("modelType", engine_.model_type)
            .str("modelVariant", engine_.model_variant)
            .str("backend", engine_.backend)
            .str("requestedBackend", cmd_.engine.backend)
            .str("languageRoute", cmd_.engine.language)
            .str("source", s.source)
            .str("device", source_->device_id())
            .str("deviceName", source_->device_name())
            .integer("sampleRate", kSampleRate)
            .integer("channels", 1)
            .str("strategy", "vad-utterance")
            .null("effectiveChunkMs")
            .integer("partialIntervalMs", v.partial_ms)
            .integer("maxQueueMs", s.max_queue_ms)
            .str("overrunPolicy", s.source == "mic" ? "drop-oldest" : "backpressure")
            .raw("vad", vad)
            .integer("threads", cmd_.engine.threads)
            .real("loadMs", engine_.load_ms, 1);
        out.emit(ready);
        out.emit(Frame("status").str("state", "listening"));
        started_ = std::chrono::steady_clock::now();

        loop();

        source_->stop();
        if (source_->input_truncated())
            out.warning("pcm_truncated", "stdin ended inside a " + s.pcm_format + " sample; the partial sample was ignored");
        emit_stats();
        out.emit(Frame("status").str("state", "stopped"));
        const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
        out.emit(Frame("stopped")
                     .str("reason", stop_reason_)
                     .real("audioSeconds", static_cast<double>(seg_.clock()) / kSampleRate)
                     .real("wallSeconds", wall)
                     .integer("utterances", static_cast<long long>(utterances_))
                     .integer("droppedSamples", static_cast<long long>(dropped_)));
        return kExitOk;
    }

private:
    static std::string fmt(float f) {
        char b[32];
        std::snprintf(b, sizeof b, "%.1f", static_cast<double>(f));
        return b;
    }

    std::string utt_id(std::uint64_t n) const { return "utt-" + std::to_string(n); }

    void begin_stop(const std::string & reason) {
        if (stopping_) return;
        stopping_ = true;
        stop_reason_ = reason;
        Emitter::instance().emit(Frame("status").str("state", "stopping").str("reason", reason));
        // Stop capture/reading; audio already queued is still processed.
        source_->stop();
    }

    void handle_control() {
        if (!control_) return;
        ControlMessage m;
        auto & out = Emitter::instance();
        while (control_->pop(m)) {
            if (m.kind == ControlMessage::Kind::Eof) {
                begin_stop("input_closed");
            } else if (m.kind == ControlMessage::Kind::Invalid) {
                out.error(m.code, m.message, false);
            } else if (m.cmd == "stop") {
                begin_stop("requested");
            } else if (m.cmd == "flush") {
                if (seg_.flush()) finalize("flush");
            } else if (m.cmd == "get_stats") {
                emit_stats();
            } else if (m.cmd == "pause") {
                if (!paused_ && seg_.flush()) finalize("pause");
                paused_ = true;
                if (!stopping_) out.emit(Frame("status").str("state", "paused"));
            } else if (m.cmd == "resume") {
                paused_ = false;
                if (!stopping_) out.emit(Frame("status").str("state", "listening"));
            }
        }
    }

    void loop() {
        const std::size_t frame = kSampleRate / 50;
        const std::uint64_t stats_every =
            static_cast<std::uint64_t>(cmd_.serve.stats_interval_ms) * kSampleRate / 1000;
        std::uint64_t next_stats = stats_every;
        std::vector<float> buf;
        while (true) {
            handle_control();
            if (g_signal_stop) begin_stop("signal");
            if (Emitter::instance().output_broken()) begin_stop("output_closed");

            const std::uint64_t dropped = queue_->dropped();
            if (dropped != dropped_) {
                const std::uint64_t gap = dropped - dropped_;
                if (seg_.flush()) finalize("overrun");
                Emitter::instance().warning(
                    "audio_overrun", "audio backlog exceeded --max-queue-ms; dropped " + std::to_string(gap) +
                                         " samples (" + std::to_string(to_ms(gap)) + " ms) at t=" +
                                         std::to_string(to_ms(seg_.clock())) + " ms");
                seg_.skip(gap);
                dropped_ = dropped;
            }

            const std::size_t got = queue_->pop(buf, frame, 50);
            if (got == 0) {
                if (queue_->drained()) break;
                continue;
            }
            if (paused_) {
                seg_.skip(got);
                paused_samples_ += got;
            } else {
                process(buf.data(), got);
            }
            if (stats_every && seg_.clock() >= next_stats) {
                emit_stats();
                next_stats = seg_.clock() + stats_every;
            }
            if (got < frame && queue_->drained()) break;
        }
        if (seg_.flush()) finalize(stop_reason_ == "eof" && !stopping_ ? "eof" : "stop");
        if (!stopping_) stop_reason_ = "eof";  // file or stdin source reached its end
    }

    void process(const float * data, std::size_t n) {
        auto & out = Emitter::instance();
        switch (seg_.feed(data, n)) {
            case Segmenter::Action::SpeechStart:
                last_partial_.clear();
                out.emit(Frame("speech")
                             .str("state", "started")
                             .str("id", utt_id(seg_.utterance_id()))
                             .integer("t0", to_ms(seg_.utterance_start())));
                break;
            case Segmenter::Action::Partial:
                // Adaptive: skip partials while inference is behind real time.
                if (queue_->backlog() < static_cast<std::size_t>(cmd_.serve.vad.partial_ms) * kSampleRate / 1000)
                    decode_partial();
                else
                    ++skipped_partials_;
                break;
            case Segmenter::Action::Final:
                finalize(reason_name(seg_.end_reason()));
                break;
            case Segmenter::Action::None:
                break;
        }
    }

    bool decode(parakeet::EngineResult & r) {
        const auto & u = seg_.utterance();
        r = engine_.engine->transcribe_samples(u.data(), static_cast<int>(u.size()), kSampleRate);
        decode_ms_ += r.total_ms;
        decoded_samples_ += u.size();
        return true;
    }

    void decode_partial() {
        parakeet::EngineResult r;
        try {
            decode(r);
        } catch (const std::exception & e) {
            Emitter::instance().diag(LogLevel::Warn, std::string("partial decode failed: ") + e.what());
            return;
        }
        if (r.text.empty() || r.text == last_partial_) return;
        last_partial_ = r.text;
        Emitter::instance().emit(Frame("partial")
                                     .str("id", utt_id(seg_.utterance_id()))
                                     .integer("t0", to_ms(seg_.utterance_start()))
                                     .integer("t1", to_ms(seg_.utterance_end()))
                                     .str("text", r.text)
                                     .str("languageRoute", cmd_.engine.language)
                                     .boolean("isFinal", false)
                                     .real("durationMs", r.total_ms, 1));
    }

    void finalize(const std::string & reason) {
        auto & out = Emitter::instance();
        const std::string id = utt_id(seg_.utterance_id());
        const long long t0 = to_ms(seg_.utterance_start());
        const long long t1 = to_ms(seg_.utterance_end());
        const std::size_t samples = seg_.utterance().size();
        out.emit(Frame("speech").str("state", "ended").str("id", id).integer("t1", t1).str("reason", reason));
        parakeet::EngineResult r;
        bool ok = true;
        try {
            decode(r);
        } catch (const std::exception & e) {
            ok = false;
            out.error("inference_failed", "decoding " + id + " (" + std::to_string(t0) + "-" + std::to_string(t1) +
                                              " ms) failed: " + e.what(), false, id);
        }
        if (ok) {
            const double audio_ms = static_cast<double>(samples) * 1000.0 / kSampleRate;
            out.emit(Frame("final")
                         .str("id", id)
                         .integer("t0", t0)
                         .integer("t1", t1)
                         .str("text", r.text)
                         .str("languageRoute", cmd_.engine.language)
                         .boolean("isFinal", true)
                         .real("durationMs", r.total_ms, 1)
                         .real("rtf", audio_ms > 0 ? r.total_ms / audio_ms : 0.0, 4));
        }
        ++utterances_;
        last_partial_.clear();
        seg_.commit_final();
        if (seg_.in_speech()) {
            // Max-length cut: speech continues under a new id.
            out.emit(Frame("speech")
                         .str("state", "started")
                         .str("id", utt_id(seg_.utterance_id()))
                         .integer("t0", to_ms(seg_.utterance_start()))
                         .boolean("continued", true));
        }
    }

    void emit_stats() {
        const double decoded_s = static_cast<double>(decoded_samples_) / kSampleRate;
        const std::string state = stopping_ ? "stopping" : paused_ ? "paused" : "listening";
        Emitter::instance().emit(Frame("stats")
                                     .str("state", state)
                                     .real("audioSeconds", static_cast<double>(seg_.clock()) / kSampleRate)
                                     .real("processedSeconds", decode_ms_ / 1000.0)
                                     .real("decodedAudioSeconds", decoded_s)
                                     .integer("queueMs", to_ms(queue_->backlog()))
                                     .integer("droppedSamples", static_cast<long long>(dropped_))
                                     .integer("pausedSamples", static_cast<long long>(paused_samples_))
                                     .integer("skippedPartials", static_cast<long long>(skipped_partials_))
                                     .integer("utterances", static_cast<long long>(utterances_))
                                     .real("rtf", decoded_s > 0 ? (decode_ms_ / 1000.0) / decoded_s : 0.0, 4));
    }

    const Command & cmd_;
    std::string version_;
    Segmenter seg_;
    LoadedEngine engine_;
    std::unique_ptr<AudioQueue> queue_;
    std::unique_ptr<AudioSource> source_;
    std::shared_ptr<ControlChannel> control_;
    std::chrono::steady_clock::time_point started_;
    std::string last_partial_;
    std::string stop_reason_ = "eof";
    bool stopping_ = false;
    bool paused_ = false;
    std::uint64_t dropped_ = 0, paused_samples_ = 0, skipped_partials_ = 0, utterances_ = 0, decoded_samples_ = 0;
    double decode_ms_ = 0;
};

}  // namespace

int run_serve(const Command & command, const std::string & version) {
    Emitter::instance().set_session(command.serve.session.empty() ? generate_session_id() : command.serve.session);
    Session session(command, version);
    return session.run();
}

}  // namespace tp2
