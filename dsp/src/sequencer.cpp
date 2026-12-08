#include "cvspeak/sequencer.h"

#include <cmath>

namespace cvspeak {

int selectIndex(float knob, float cvVolts, int count) {
    if (count <= 0) return 0;
    int base = static_cast<int>(knob * static_cast<float>(count));
    if (base < 0) base = 0;
    if (base >= count) base = count - 1;  // knob fully clockwise
    return wrapIndex(base + static_cast<int>(std::lround(cvVolts * 12.f)), count);
}

int wrapIndex(int index, int count) {
    if (count <= 0) return 0;
    const int i = index % count;
    return i < 0 ? i + count : i;
}

int SelectCv::process(float volts) {
    const float semitones = volts * 12.f;
    const float distance = semitones - static_cast<float>(offset_);
    if (distance > 0.5f + kHysteresis || distance < -0.5f - kHysteresis) {
        offset_ = static_cast<int>(std::lround(semitones));
    }
    return offset_;
}

const char* modeName(Mode m) {
    switch (m) {
        case Mode::Word: return "WORD";
        case Mode::Phrase: return "PHRASE";
        case Mode::Scan: return "SCAN";
        case Mode::Turing: return "TURING";
    }
    return "?";
}

Mode stepMode(Mode m, int steps) {
    return static_cast<Mode>(wrapIndex(static_cast<int>(m) + steps, kNumModes));
}

// ---- TuringRegister ----------------------------------------------------------

uint32_t TuringRegister::random() {  // xorshift32
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_ = x;
}

void TuringRegister::seed(uint32_t s) {
    rng_ = s ? s : 0x9E3779B9u;
    reg_ = static_cast<uint16_t>(random() >> 8);
    k_ = 0;
}

void TuringRegister::step(float flip, int length) {
    if (length < kMinLength) length = kMinLength;
    if (length > kMaxLength) length = kMaxLength;
    if (length != len_) {
        len_ = length;
        k_ = 0;
    }
    const uint32_t mask = (1u << len_) - 1u;
    uint32_t r = reg_ & mask;
    uint32_t out = (r >> (len_ - 1)) & 1u;
    // 24 random bits against the probability, float only.
    if (flip > 0.f && static_cast<float>(random() >> 8) * (1.f / 16777216.f) < flip) out ^= 1u;
    reg_ = static_cast<uint16_t>(((r << 1) | out) & mask);
    k_ = (k_ + 1) % len_;
}

void TuringRegister::rewind() {
    if (k_ == 0) return;
    const uint32_t mask = (1u << len_) - 1u;
    const uint32_t r = reg_ & mask;
    reg_ = static_cast<uint16_t>(((r >> k_) | (r << (len_ - k_))) & mask);
    k_ = 0;
}

int TuringRegister::value8() const {
    int v = 0;
    for (int i = 0; i < 8; ++i) v |= ((reg_ >> (i % len_)) & 1) << i;
    return v;
}

// ---- PhraseSequencer ---------------------------------------------------------

void PhraseSequencer::setBank(const Bank* bank) {
    bank_ = bank;
    phrase_ = -1;
    pos_ = 0;
    spoken_ = -1;
}

int PhraseSequencer::selectPhrase(int phrase) {
    const int count = bank_ ? bank_->numPhrases() : 0;
    if (count <= 0) return -1;
    if (phrase < 0) phrase = 0;
    if (phrase >= count) phrase = count - 1;
    if (phrase != phrase_) {
        phrase_ = phrase;
        pos_ = 0;
    }
    return phrase_;
}

int PhraseSequencer::scan(int phrase, int position) {
    cue(phrase, position);
    if (phrase_ < 0) return -1;
    spoken_ = pos_;
    return bank_->phrase(phrase_).words[spoken_];
}

void PhraseSequencer::cue(int phrase, int position) {
    if (selectPhrase(phrase) < 0) return;
    pos_ = wrapIndex(position, bank_->phrase(phrase_).length);
}

int PhraseSequencer::turing(int phrase, float change, int length) {
    if (selectPhrase(phrase) < 0) return -1;
    change = change < 0.f ? 0.f : (change > 1.f ? 1.f : change);
    turing_.step(0.5f * change, length);
    const Phrase p = bank_->phrase(phrase_);
    spoken_ = (turing_.value8() * p.length) >> 8;
    pos_ = -1;  // unknown until the next step
    return p.words[spoken_];
}

int PhraseSequencer::next(int phrase) {
    if (selectPhrase(phrase) < 0) return -1;
    const Phrase p = bank_->phrase(phrase_);
    if (pos_ < 0 || pos_ >= p.length) pos_ = 0;
    spoken_ = pos_;
    pos_ = (pos_ + 1) % p.length;
    return p.words[spoken_];
}

void PhraseSequencer::reset() {
    pos_ = 0;
    spoken_ = -1;
    turing_.rewind();
}

}  // namespace cvspeak
