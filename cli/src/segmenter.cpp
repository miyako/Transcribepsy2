#include "segmenter.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tp2 {

Segmenter::Segmenter(const SegmenterOptions & o, int sample_rate) : o_(o), rate_(sample_rate) {}

Segmenter::Action Segmenter::feed(const float * frame, std::size_t n) {
    double acc = 0.0;
    for (std::size_t i = 0; i < n; ++i) acc += static_cast<double>(frame[i]) * frame[i];
    const float db = 10.0f * static_cast<float>(std::log10(acc / static_cast<double>(std::max<std::size_t>(n, 1)) + 1e-12));
    last_db_ = db;
    clock_ += n;

    // Noise floor: fast to fall, slow to rise, frozen during speech.
    if (!in_speech_) noise_db_ = db < noise_db_ ? 0.7f * noise_db_ + 0.3f * db : 0.995f * noise_db_ + 0.005f * db;
    const bool voiced = db > std::max(o_.threshold_db, noise_db_ + o_.margin_db);

    if (!in_speech_) {
        pre_roll_.insert(pre_roll_.end(), frame, frame + n);
        while (pre_roll_.size() > ms(o_.pre_roll_ms) + ms(o_.min_speech_ms)) pre_roll_.pop_front();
        voiced_run_ = voiced ? voiced_run_ + n : 0;
        if (voiced_run_ >= ms(o_.min_speech_ms)) {
            in_speech_ = true;
            ++utt_id_;
            utt_.assign(pre_roll_.begin(), pre_roll_.end());
            utt_start_ = clock_ - utt_.size();
            frame_db_.assign(utt_.size() / std::max<std::size_t>(n, 1) + 1, db);
            pre_roll_.clear();
            silence_run_ = 0;
            since_partial_ = 0;
            return Action::SpeechStart;
        }
        return Action::None;
    }

    utt_.insert(utt_.end(), frame, frame + n);
    frame_db_.push_back(db);
    silence_run_ = voiced ? 0 : silence_run_ + n;
    since_partial_ += n;

    if (silence_run_ >= ms(o_.silence_ms)) {
        // Keep ~150 ms of the trailing silence as right context for the decoder.
        const std::size_t keep = ms(150);
        const std::size_t trim = silence_run_ > keep ? silence_run_ - keep : 0;
        utt_.resize(utt_.size() - std::min(trim, utt_.size()));
        in_speech_ = false;
        end_reason_ = EndReason::Silence;
        return Action::Final;
    }
    if (utt_.size() >= ms(o_.max_utterance_ms)) {
        const std::size_t cut = quietest_cut();
        carry_.assign(utt_.begin() + static_cast<std::ptrdiff_t>(cut), utt_.end());
        utt_.resize(cut);
        in_speech_ = false;  // commit_final() re-opens with carry_
        end_reason_ = EndReason::MaxLength;
        return Action::Final;
    }
    if (o_.partial_ms > 0 && since_partial_ >= ms(o_.partial_ms)) {
        since_partial_ = 0;
        return Action::Partial;
    }
    return Action::None;
}

bool Segmenter::flush() {
    if (!in_speech_ || utt_.empty()) return false;
    in_speech_ = false;
    end_reason_ = EndReason::Flush;
    return true;
}

void Segmenter::skip(std::uint64_t samples) {
    clock_ += samples;
    pre_roll_.clear();
    voiced_run_ = 0;
}

void Segmenter::commit_final() {
    silence_run_ = 0;
    since_partial_ = 0;
    voiced_run_ = 0;
    const std::size_t frame = static_cast<std::size_t>(rate_) / 50;
    if (!carry_.empty()) {
        // Forced cut in the middle of speech: the tail becomes the next utterance.
        const std::uint64_t end = utt_start_ + utt_.size();
        const std::size_t dropped_frames = utt_.size() / frame;
        utt_.swap(carry_);
        carry_.clear();
        utt_start_ = end;
        frame_db_.erase(frame_db_.begin(),
                        frame_db_.begin() + static_cast<std::ptrdiff_t>(std::min(dropped_frames, frame_db_.size())));
        in_speech_ = true;
        ++utt_id_;
        return;
    }
    utt_.clear();
    frame_db_.clear();
}

std::size_t Segmenter::quietest_cut() const {
    // Lowest 100 ms mean level within the last 2 s; fall back to the end.
    const std::size_t frame = static_cast<std::size_t>(rate_) / 50;
    const std::size_t win = 5;
    const std::size_t span = 100;
    const std::size_t nf = frame_db_.size();
    if (nf < win + 1) return utt_.size();
    const std::size_t first = nf > span ? nf - span : 0;
    float best = std::numeric_limits<float>::max();
    std::size_t best_idx = nf;
    for (std::size_t i = first; i + win <= nf; ++i) {
        float s = 0;
        for (std::size_t k = 0; k < win; ++k) s += frame_db_[i + k];
        if (s < best) {
            best = s;
            best_idx = i + win / 2;
        }
    }
    // frame_db_ starts at the utterance start (pre-roll frames included).
    return std::min(utt_.size(), std::max<std::size_t>(best_idx * frame, frame));
}

}  // namespace tp2
