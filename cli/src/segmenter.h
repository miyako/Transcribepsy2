// Utterance segmentation for the vad-utterance strategy (docs/audio.md).
//
// TranscribePsy2 GGUFs load as standard TDT models; the pinned engine's push
// stream for standard TDT re-encodes 30 s windows and rejects smaller explicit
// chunks. The CLI therefore:
//
//   1. runs an adaptive energy VAD on 20 ms frames,
//   2. accumulates one utterance (with pre-roll) while speech is active,
//   3. every `partial_ms` of new speech, asks for a re-decode of the utterance
//      so far (a replaceable `partial` hypothesis),
//   4. after `silence_ms` of silence, at `max_utterance_ms` (cut at the
//      quietest 100 ms of the last 2 s) or on flush, asks for the `final`.
//
// The segmenter owns the session sample clock: every sample delivered by the
// source advances it, including audio skipped while paused or dropped on
// overrun (skip()), so utterance times stay on the captured timeline.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace tp2 {

struct SegmenterOptions {
    float threshold_db = -45.0f;     // absolute floor for "voiced"
    float margin_db = 10.0f;         // voiced if above noise floor + margin
    int   min_speech_ms = 200;       // voiced time needed to open an utterance
    int   silence_ms = 600;          // trailing silence that closes it (hangover)
    int   pre_roll_ms = 300;         // audio kept from before the onset
    int   max_utterance_ms = 20000;  // hard cap; forces a final
    int   partial_ms = 700;          // 0 disables partials
};

class Segmenter {
public:
    enum class Action { None, SpeechStart, Partial, Final };
    enum class EndReason { Silence, MaxLength, Flush };

    explicit Segmenter(const SegmenterOptions & o, int sample_rate = 16000);

    // Feed exactly one frame (20 ms at 16 kHz). At most one action per frame.
    Action feed(const float * frame, std::size_t n);
    // Close an open utterance now (stop / flush / pause / overrun).
    // Returns true when there is an utterance to finalize.
    bool flush();
    // Advance the clock over audio that is not analysed (paused or dropped).
    // Must not be called while an utterance is open; flush() first.
    void skip(std::uint64_t samples);

    // Valid after SpeechStart / Partial / Final / flush()==true.
    const std::vector<float> & utterance() const { return utt_; }
    std::uint64_t utterance_start() const { return utt_start_; }
    std::uint64_t utterance_end() const { return utt_start_ + utt_.size(); }
    std::uint64_t utterance_id() const { return utt_id_; }
    EndReason end_reason() const { return end_reason_; }

    float last_level_db() const { return last_db_; }
    float noise_floor_db() const { return noise_db_; }
    bool in_speech() const { return in_speech_; }
    std::uint64_t clock() const { return clock_; }

    // After a Final has been consumed. Starts the next utterance immediately
    // (with a new id) when a max-length cut left speech in progress.
    void commit_final();

private:
    std::size_t ms(int v) const { return static_cast<std::size_t>(v) * static_cast<std::size_t>(rate_) / 1000; }
    std::size_t quietest_cut() const;

    SegmenterOptions o_;
    int rate_;
    std::uint64_t clock_ = 0;
    std::deque<float> pre_roll_;
    std::vector<float> utt_;
    std::vector<float> carry_;
    std::vector<float> frame_db_;
    std::uint64_t utt_start_ = 0;
    std::uint64_t utt_id_ = 0;
    std::size_t voiced_run_ = 0, silence_run_ = 0, since_partial_ = 0;
    bool in_speech_ = false;
    EndReason end_reason_ = EndReason::Silence;
    float noise_db_ = -60.0f;
    float last_db_ = -100.0f;
};

}  // namespace tp2
