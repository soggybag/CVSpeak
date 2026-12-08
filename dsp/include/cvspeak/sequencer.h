#pragma once
// Speech modes, the Phrase-mode word sequencer, and the knob + CV selection
// mapping. Shared so VCV and the hardware select and step identically.

#include "cvspeak/bank.h"

namespace cvspeak {

enum class Mode : uint8_t {
    Word,    // TRIG speaks the selected word
    Phrase,  // TRIG speaks the next word of the selected phrase
    Scan,    // TRIG speaks the word of the phrase at the SEL CV position
    Turing,  // TRIG steps a looping shift register that picks words from the phrase
};
constexpr int kNumModes = 4;

const char* modeName(Mode m);          // "WORD", "PHRASE", "SCAN", "TURING"
Mode stepMode(Mode m, int steps);      // cycles through the modes, wrapping
// Word mode selects from the vocabulary; the other modes select a phrase.
inline bool selectsPhrase(Mode m) { return m != Mode::Word; }

// Turing Machine style looping shift register (after the Music Thinking
// Machines module). Each step rotates the loop by one bit; the bit that wraps
// around flips with probability `flip`. flip 0 = a locked loop that repeats
// every `length` steps; 0.5 = new random bits every step.
class TuringRegister {
public:
    static constexpr int kMinLength = 2, kMaxLength = 16;

    void seed(uint32_t s);
    void step(float flip, int length);
    // Undoes the rotations since the last rewind, so the next step repeats the
    // loop's first step. Bits that flipped since then stay flipped.
    void rewind();
    // An 8-bit value read from the loop (bit i = loop bit i mod length).
    int value8() const;

    uint16_t bits() const { return reg_; }
    int length() const { return len_; }
    int stepInLoop() const { return k_; }   // steps since the last rewind, mod length

private:
    uint32_t random();
    uint16_t reg_ = 0x5A3C;
    int len_ = 8;
    int k_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
};

// Maps a selection knob (0..1) plus CV (volts) to an index in [0, count).
// CV moves one item per semitone (1/12 V), so a sequencer or quantizer can
// pick words by note. Results wrap around at either end.
int selectIndex(float knob, float cvVolts, int count);

// Wraps any index into [0, count).
int wrapIndex(int index, int count);

// SEL CV to an item offset (one item per semitone), with hysteresis so a CV
// sitting near the boundary between two items doesn't flicker between them.
class SelectCv {
public:
    // Hysteresis in semitones beyond the halfway point between items.
    static constexpr float kHysteresis = 0.15f;
    int process(float volts);
    int offset() const { return offset_; }

private:
    int offset_ = 0;
};

class PhraseSequencer {
public:
    PhraseSequencer() = default;
    explicit PhraseSequencer(const Bank* bank) : bank_(bank) {}
    // Switches banks; the next trigger starts the selected phrase from the top.
    void setBank(const Bank* bank);

    // Returns the word index (into the bank's words) to speak for this trigger and
    // advances, wrapping at the end. Selecting a different phrase starts it
    // from its first word. Returns -1 if there are no phrases.
    int next(int phrase);

    // Scan mode: the word at `position` (wrapped) in the phrase. cue() only
    // updates the display state (which word the next trigger speaks).
    int scan(int phrase, int position);
    void cue(int phrase, int position);

    // Turing mode: steps the register and maps its value onto the phrase.
    // `change` 0..1 sets the flip probability 0..0.5 (1 = fully random).
    int turing(int phrase, float change, int length);
    const TuringRegister& turingRegister() const { return turing_; }
    void seed(uint32_t s) { turing_.seed(s); }

    // The next trigger speaks the first word of the current phrase (Phrase
    // mode) or the first step of the loop (Turing mode).
    void reset();

    int phrase() const { return phrase_; }           // -1 before the first trigger
    int spokenPosition() const { return spoken_; }   // word last spoken, -1 after reset
    int nextPosition() const { return pos_; }        // word the next trigger speaks

private:
    const Bank* bank_ = &Bank::builtin();
    int phrase_ = -1;
    int pos_ = 0;
    int spoken_ = -1;
    TuringRegister turing_;

    int selectPhrase(int phrase);  // clamps, returns the index or -1
};

}  // namespace cvspeak
