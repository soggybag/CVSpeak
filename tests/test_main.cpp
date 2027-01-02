// Unit tests for the DSP core. Tiny self-contained runner, no dependencies.
//   make test

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "cvspeak/bank.h"
#include "cvspeak/calibration.h"
#include "cvspeak/lpc_analysis.h"
#include "cvspeak/lpc_encoder.h"
#include "cvspeak/lpc_format.h"
#include "cvspeak/lpc_synth.h"
#include "cvspeak/sequencer.h"
#include "cvspeak/settings_store.h"
#include "cvspeak/ui.h"
#include "cvspeak/voice.h"

using namespace cvspeak;

static int g_failures = 0;
#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

constexpr int kRate = 48000;

static int findWord(const char* name) {
    for (int i = 0; i < kNumWords; ++i)
        if (std::strcmp(kWords[i].name, name) == 0) return i;
    return -1;
}

// Speaks `word` once and returns the host-rate audio until EOW (or a 5 s cap).
static std::vector<float> speak(int word, float pitch = -1.f, float speed = 1.f, float intonation = 1.f,
                                int* eowCount = nullptr) {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    in.word = word;
    in.pitch = pitch;
    in.speed = speed;
    in.intonation = intonation;
    in.trig = true;
    VoiceOutputs outs;
    std::vector<float> audio;
    int eows = 0;
    for (int i = 0; i < 5 * kRate; ++i) {
        float s;
        v.process(in, &s, 1, outs);
        in.trig = false;
        audio.push_back(s);
        if (outs.eow) {
            ++eows;
            break;
        }
    }
    if (eowCount) *eowCount = eows;
    return audio;
}

// ---- format ---------------------------------------------------------------

static void testQuantizersRoundTrip() {
    for (int c = 0; c < lpc::kOrder; ++c) {
        const int levels = 1 << lpc::kKBits[c];
        for (int code = 0; code < levels; ++code) CHECK(lpc::quantizeK(c, lpc::kValue(c, code)) == code);
        for (int code = 1; code < levels; ++code) CHECK(lpc::kValue(c, code) > lpc::kValue(c, code - 1));
        CHECK(std::fabs(lpc::kValue(c, 0)) < 1.f);
    }
    for (int code = 1; code < lpc::kEnergyStop; ++code)
        CHECK(lpc::quantizeEnergy(lpc::energyAmplitude(code)) == code);
    CHECK(lpc::quantizeEnergy(0.f) == lpc::kEnergySilent);
    CHECK(lpc::quantizeEnergy(1e-6f) == lpc::kEnergySilent);
    for (int code = 1; code < 64; ++code) CHECK(lpc::quantizePitch(lpc::pitchPeriod(code)) == code);
    CHECK(lpc::quantizePitch(0.f) == 0);
}

static void testBitstreamRoundTrip() {
    std::vector<lpc::FrameCodes> frames;
    uint32_t seed = 1;
    auto rnd = [&seed](int n) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 16) % static_cast<uint32_t>(n));
    };
    for (int i = 0; i < 200; ++i) {
        lpc::FrameCodes f;
        f.energy = static_cast<uint8_t>(rnd(15));  // 0..14, never stop
        f.repeat = rnd(4) == 0;
        f.pitch = static_cast<uint8_t>(rnd(3) == 0 ? 0 : rnd(64));
        for (int c = 0; c < lpc::kOrder; ++c) f.k[c] = static_cast<uint8_t>(rnd(1 << lpc::kKBits[c]));
        frames.push_back(f);
    }
    uint8_t buf[4096];
    lpc::BitWriter w(buf, sizeof buf);
    for (const auto& f : frames) lpc::writeFrame(w, f);
    CHECK(!w.overflow());

    lpc::BitReader r(buf, w.bytes());
    for (const auto& want : frames) {
        lpc::FrameCodes got;
        CHECK(lpc::readFrame(r, got));
        CHECK(got.energy == want.energy);
        if (want.energy == lpc::kEnergySilent) continue;
        CHECK(got.repeat == want.repeat);
        CHECK(got.pitch == want.pitch);
        if (want.repeat) continue;
        const int n = want.pitch ? lpc::kOrder : lpc::kUnvoicedOrder;
        for (int c = 0; c < n; ++c) CHECK(got.k[c] == want.k[c]);
    }
}

// ---- analysis + lattice ----------------------------------------------------

// Synthesizes noise through the lattice with known coefficients, then checks
// Levinson recovers them. This pins down the encoder/decoder sign convention.
static void testLevinsonInvertsLattice() {
    const float k[lpc::kOrder] = {-0.8f, 0.5f, -0.3f, 0.2f, -0.1f, 0.1f, 0.05f, -0.05f, 0.f, 0.02f};
    LatticeFilter lattice;
    std::vector<float> x(40000);
    uint32_t s = 7;
    for (float& v : x) {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        v = lattice.process((s & 1u) ? 1.f : -1.f, k);
    }
    float r[lpc::kOrder + 1], est[lpc::kOrder];
    lpc::autocorrelate(x.data(), static_cast<int>(x.size()), r, lpc::kOrder);
    lpc::levinson(r, lpc::kOrder, est);
    for (int i = 0; i < lpc::kOrder; ++i) CHECK(std::fabs(est[i] - k[i]) < 0.03f);
}

static void testPitchDetector() {
    std::vector<float> x(400);
    for (int i = 0; i < 400; ++i) {
        const float ph = 6.2831853f * static_cast<float>(i) / 61.5f;  // 130 Hz at 8 kHz
        x[i] = std::sin(ph) + 0.5f * std::sin(2.f * ph) + 0.3f * std::sin(3.f * ph);
    }
    float corr = 0.f;
    const float p = lpc::detectPitch(x.data(), 400, 16, 160, 0.5f, &corr);
    CHECK(std::fabs(p - 61.5f) < 1.f);
    CHECK(corr > 0.9f);
}

// Real frames measured from the `say` recordings (corr, k1, zcr, belowPeak).
static void testVoicingDecision() {
    struct Case {
        const char* what;
        lpc::VoicingFeatures f;
        bool voiced;
    } cases[] = {
        {"AT vowel on a glide", {0.36f, -0.23f, 0.25f, 1}, true},
        {"NYARLATHOTEP final 'e' glide", {0.45f, -0.31f, 0.09f, 1}, true},
        {"ARE falling glide", {0.41f, -0.76f, 0.10f, 0}, true},
        {"SPELL vowel", {0.49f, -0.31f, 0.14f, 1}, true},
        {"AM vowel onset", {0.50f, 0.01f, 0.37f, 0}, true},
        {"clear vowel", {0.95f, -0.80f, 0.08f, 0}, true},
        {"COMIC 'k' burst", {0.29f, -0.19f, 0.40f, 2}, false},
        {"STRONGEST plosive", {0.22f, -0.09f, 0.23f, 2}, false},
        {"AT final 't' hiss", {0.37f, 0.39f, 0.44f, 7}, false},
        {"NYARLATHOTEP 'th'", {0.25f, 0.21f, 0.40f, 4}, false},
        {"loud 'sh' near peak", {0.30f, 0.60f, 0.45f, 1}, false},
    };
    for (const Case& c : cases) {
        const bool got = lpc::classifyVoiced(c.f);
        if (got != c.voiced) std::printf("  %s: expected %s\n", c.what, c.voiced ? "voiced" : "unvoiced");
        CHECK(got == c.voiced);
    }
}

// ---- word bank -------------------------------------------------------------

static void testEveryWordDecodesCleanly() {
    CHECK(kNumWords >= 20);
    for (int w = 0; w < kNumWords; ++w) {
        int eows = 0;
        const std::vector<float> a = speak(w, -1.f, 1.f, 1.f, &eows);
        CHECK(eows == 1);
        // Duration ≈ frames × 25 ms (the final frame fades into the stop).
        const float seconds = static_cast<float>(a.size()) / kRate;
        const float expected = static_cast<float>(kWords[w].frames) * 0.025f;
        CHECK(std::fabs(seconds - expected) < 0.03f);
        float peak = 0.f, energy = 0.f;
        bool finite = true;
        for (float s : a) {
            finite = finite && std::isfinite(s);
            peak = std::fmax(peak, std::fabs(s));
            energy += s * s;
        }
        CHECK(finite);
        CHECK(peak <= 1.f);    // output stage
        CHECK(energy > 1.f);   // actually audible
        if (!(peak < 2.f) || !(energy > 1.f)) std::printf("  word %s: peak %.2f\n", kWords[w].name,
                                                          static_cast<double>(peak));
    }
}

// Regression: loud frames with a vowel-like spectrum (K1 well below zero)
// must not be encoded as unvoiced, or they play as noise bursts. This used to
// happen on fast pitch glides ("are", "five", "I", "hello"...).
static void testNoVowelNoiseBursts() {
    int bad = 0;
    for (int w = 0; w < kNumWords; ++w) {
        lpc::BitReader r(kWords[w].data, kWords[w].bytes);
        lpc::FrameCodes f;
        float k1 = 0.f;
        int frame = 0;
        while (lpc::readFrame(r, f) && f.energy != lpc::kEnergyStop) {
            if (f.energy != lpc::kEnergySilent && !f.repeat) k1 = lpc::kValue(0, f.k[0]);
            if (f.energy >= 7 && f.pitch == 0 && k1 < -0.4f) {
                std::printf("  %s frame %d: loud vowel-like frame is unvoiced\n", kWords[w].name, frame);
                ++bad;
            }
            ++frame;
        }
    }
    CHECK(bad == 0);
}

static void testSpeedChangesDurationNotPitch() {
    const int w = findWord("OSCILLATOR");
    CHECK(w >= 0);
    const size_t normal = speak(w, -1.f, 1.f).size();
    const size_t fast = speak(w, -1.f, 2.f).size();
    const size_t slow = speak(w, -1.f, 0.5f).size();
    CHECK(std::fabs(static_cast<float>(fast) / static_cast<float>(normal) - 0.5f) < 0.05f);
    CHECK(std::fabs(static_cast<float>(slow) / static_cast<float>(normal) - 2.f) < 0.1f);
    // Pitch changes must not change duration.
    CHECK(speak(w, 1.f, 1.f).size() == normal);
}

// Monotone (intonation 0): the voiced pitch must follow V/Oct exactly.
static void testMonotonePitchFollowsVoct() {
    const int w = findWord("ZERO");
    CHECK(w >= 0);
    auto measuredHz = [w](float volts) {
        const std::vector<float> a = speak(w, volts, 1.f, 0.f);
        // Analyze 40 ms from the middle of the word (well inside the vowel).
        const int len = 1920;
        const int start = static_cast<int>(a.size()) / 2 - len / 2;
        float corr = 0.f;
        const float period = lpc::detectPitch(a.data() + start, len, 48, 960, 0.3f, &corr);
        return period > 0.f ? static_cast<float>(kRate) / period : 0.f;
    };
    const float c3 = measuredHz(-1.f);
    const float c4 = measuredHz(0.f);
    CHECK(std::fabs(c3 / 130.81f - 1.f) < 0.03f);
    CHECK(std::fabs(c4 / 261.63f - 1.f) < 0.03f);
    if (std::fabs(c3 / 130.81f - 1.f) >= 0.03f || std::fabs(c4 / 261.63f - 1.f) >= 0.03f)
        std::printf("  measured %.1f Hz and %.1f Hz\n", static_cast<double>(c3), static_cast<double>(c4));
}

// The excitation is normalized, so the Chirp amount changes tone, not level.
static void testChirpKeepsLoudness() {
    auto rmsDb = [](float chirp) {
        Voice v;
        v.setSampleRate(kRate);
        VoiceInputs in;
        in.word = findWord("ZERO");
        in.chirp = chirp;
        in.trig = true;
        VoiceOutputs outs;
        float sum = 0.f;
        int n = 0;
        do {
            float s;
            v.process(in, &s, 1, outs);
            in.trig = false;
            sum += s * s;
            ++n;
        } while (!outs.eow && n < 5 * kRate);
        return 10.f * std::log10(sum / static_cast<float>(n));
    };
    CHECK(std::fabs(rmsDb(0.f) - rmsDb(1.f)) < 4.f);
    CHECK(std::fabs(rmsDb(0.f) - rmsDb(0.5f)) < 2.5f);
}

// ---- Phase 3a: formant, bend, carrier -------------------------------------

// Speaks in.word once (trig is set here) until EOW or 5 s. If carrierHz > 0,
// a sine carrier of that frequency and amplitude is patched in.
static std::vector<float> render(VoiceInputs in, float carrierHz = 0.f, float carrierAmp = 0.f) {
    Voice v;
    v.setSampleRate(kRate);
    in.trig = true;
    VoiceOutputs outs;
    std::vector<float> audio;
    float phase = 0.f;
    for (int i = 0; i < 5 * kRate; ++i) {
        float c = carrierAmp * std::sin(phase);
        phase += 6.2831853f * carrierHz / static_cast<float>(kRate);
        if (phase > 6.2831853f) phase -= 6.2831853f;
        in.carrier = carrierHz > 0.f ? &c : nullptr;
        float s;
        v.process(in, &s, 1, outs);
        in.trig = false;
        audio.push_back(s);
        if (outs.eow) break;
    }
    return audio;
}

// Pitch of a 40 ms window from the middle of the audio, in Hz (0 if none).
static float midPitchHz(const std::vector<float>& a) {
    const int len = 1920;
    const int start = static_cast<int>(a.size()) / 2 - len / 2;
    float corr = 0.f;
    const float period = lpc::detectPitch(a.data() + start, len, 48, 960, 0.3f, &corr);
    return period > 0.f ? static_cast<float>(kRate) / period : 0.f;
}

static int midZeroCrossings(const std::vector<float>& a) {
    const int len = 4800;  // 100 ms
    const int start = static_cast<int>(a.size()) / 2 - len / 2;
    int n = 0;
    for (int i = start + 1; i < start + len; ++i)
        if ((a[i] >= 0.f) != (a[i - 1] >= 0.f)) ++n;
    return n;
}

static float rmsDb(const std::vector<float>& a) {
    float sum = 0.f;
    for (float s : a) sum += s * s;
    return 10.f * std::log10(sum / static_cast<float>(a.size()));
}

static void testFormantKeepsPitchAndDuration() {
    VoiceInputs in;
    in.word = findWord("ZERO");
    in.intonation = 0.f;
    const std::vector<float> base = render(in);
    for (float f : {-1.f, 1.f}) {
        in.formant = f;
        const std::vector<float> a = render(in);
        CHECK(std::abs(static_cast<int>(a.size()) - static_cast<int>(base.size())) < kRate / 40);
        CHECK(std::fabs(midPitchHz(a) / 130.81f - 1.f) < 0.03f);
    }
}

static void testFormantShiftsSpectrum() {
    VoiceInputs in;
    in.word = findWord("NINE");
    in.intonation = 0.f;
    in.formant = -1.f;
    const int down = midZeroCrossings(render(in));
    in.formant = 0.f;
    const int normal = midZeroCrossings(render(in));
    in.formant = 1.f;
    const int up = midZeroCrossings(render(in));
    CHECK(down < normal);
    CHECK(normal < up);
}

static void testBendChangesSoundSafely() {
    VoiceInputs in;
    in.word = findWord("COMPUTER");
    CHECK(render(in) == render(in));  // bend 0 is deterministic
    {  // dead zone: up to 10% sounds exactly like 0
        const auto clean = render(in);
        in.bend = 0.099f;
        CHECK(render(in) == clean);
        in.bend = 0.f;
    }
    in.bend = 1.f;
    CHECK(render(in) != render(VoiceInputs{}));

    // Bend glitches differently on every trigger of the same voice.
    {
        Voice v;
        v.setSampleRate(kRate);
        VoiceOutputs outs;
        std::vector<float> takes[2];
        for (auto& take : takes) {
            VoiceInputs t = in;
            t.trig = true;
            for (int i = 0; i < kRate / 2; ++i) {
                float s;
                v.process(t, &s, 1, outs);
                t.trig = false;
                take.push_back(s);
            }
        }
        CHECK(takes[0] != takes[1]);
    }

    for (int w = 0; w < kNumWords; ++w) {
        in.word = w;
        for (int rep = 0; rep < 3; ++rep) {
            const std::vector<float> a = render(in);
            CHECK(a.size() < static_cast<size_t>(5 * kRate));  // still ends (EOW)
            bool finite = true;
            float peak = 0.f;
            for (float s : a) {
                finite = finite && std::isfinite(s);
                peak = std::fmax(peak, std::fabs(s));
            }
            CHECK(finite);
            CHECK(peak <= 1.f);  // output stage
        }
    }
}

static void testCarrierSetsPitch() {
    VoiceInputs in;
    in.word = findWord("ZERO");
    in.intonation = 0.f;
    in.blend = 1.f;
    const float hz = midPitchHz(render(in, 440.f, 0.3f));
    CHECK(std::fabs(hz / 440.f - 1.f) < 0.03f);
    if (std::fabs(hz / 440.f - 1.f) >= 0.03f) std::printf("  measured %.1f Hz\n", static_cast<double>(hz));
}

static void testCarrierLevelIsNormalized() {
    VoiceInputs in;
    in.word = findWord("ZERO");
    in.blend = 1.f;
    const float quiet = rmsDb(render(in, 220.f, 0.1f));
    const float loud = rmsDb(render(in, 220.f, 1.f));
    CHECK(std::fabs(quiet - loud) < 3.f);
}

static void testBlendZeroIgnoresCarrier() {
    VoiceInputs in;
    in.word = findWord("HELLO");
    in.blend = 0.f;
    CHECK(render(in, 330.f, 0.8f) == render(in));
}

static void testSoftClipShape() {
    CHECK(Voice::softClip(0.f) == 0.f);
    CHECK(Voice::softClip(0.5f) == 0.5f);  // untouched below the knee
    CHECK(Voice::softClip(-0.7f) == -0.7f);
    CHECK(std::fabs(Voice::softClip(0.7001f) - 0.7001f) < 1e-4f);  // no corner at the knee
    float prev = -2.f;
    for (float x = -20.f; x <= 20.f; x += 0.01f) {
        const float y = Voice::softClip(x);
        CHECK(y > prev - 1e-6f);  // monotonic
        CHECK(std::fabs(y) < 1.f + 1e-6f);
        CHECK(Voice::softClip(-x) == -y);  // symmetric
        prev = y;
    }
    CHECK(Voice::softClip(1.3f) > 0.9f);  // a typical overload still gets through
}

// ---- voice behavior --------------------------------------------------------

static void testSilentUntilTriggered() {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    VoiceOutputs outs;
    for (int i = 0; i < 1000; ++i) {
        float s;
        v.process(in, &s, 1, outs);
        CHECK(s == 0.f);
        CHECK(!outs.eow);
    }
    CHECK(!v.speaking());
    CHECK(v.currentWord() == -1);
}

// RESET only rewinds the phrase; it must not cut off the word being spoken.
static void testResetDoesNotCutWord() {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    VoiceOutputs outs;
    float s;
    in.trig = true;
    v.process(in, &s, 1, outs);
    CHECK(v.speaking());
    in.trig = false;
    in.reset = true;
    v.process(in, &s, 1, outs);
    CHECK(v.speaking());
}

// ---- selection + sequencer -------------------------------------------------

static void testSelectIndex() {
    CHECK(selectIndex(0.f, 0.f, 30) == 0);
    CHECK(selectIndex(1.f, 0.f, 30) == 29);       // fully clockwise = last item
    CHECK(selectIndex(0.5f, 0.f, 30) == 15);
    CHECK(selectIndex(0.f, 1.f / 12.f, 30) == 1);  // one semitone = one item
    CHECK(selectIndex(0.f, 1.f, 30) == 12);        // one octave = twelve items
    CHECK(selectIndex(0.f, -1.f / 12.f, 30) == 29);  // wraps below zero
    CHECK(selectIndex(1.f, 1.f / 12.f, 30) == 0);    // wraps past the end
    CHECK(selectIndex(0.f, 0.04f, 30) == 0);         // CV snaps to the nearest semitone
    CHECK(selectIndex(0.f, 0.05f, 30) == 1);
    CHECK(selectIndex(0.7f, 3.f, 1) == 0);
    CHECK(selectIndex(0.5f, 0.f, 0) == 0);
}

static void testPhraseDataIsValid() {
    CHECK(kNumPhrases >= 1);
    for (int p = 0; p < kNumPhrases; ++p) {
        CHECK(kPhrases[p].length > 0);
        for (int i = 0; i < kPhrases[p].length; ++i) CHECK(kPhrases[p].words[i] < kNumWords);
    }
}

static const uint16_t kAbc[] = {5, 6, 7};
static const uint16_t kXy[] = {1, 2};
static const Phrase kTestPhrases[] = {{"A B C", kAbc, 3}, {"X Y", kXy, 2}};
static const Bank kTestBank = Bank::fromArrays(nullptr, 0, kTestPhrases, 2);

static void testSequencerAdvancesAndWraps() {
    PhraseSequencer seq(&kTestBank);
    CHECK(seq.phrase() == -1);
    CHECK(seq.next(0) == 5);
    CHECK(seq.spokenPosition() == 0);
    CHECK(seq.nextPosition() == 1);
    CHECK(seq.next(0) == 6);
    CHECK(seq.next(0) == 7);
    CHECK(seq.nextPosition() == 0);
    CHECK(seq.next(0) == 5);  // wrapped
}

static void testSequencerReset() {
    PhraseSequencer seq(&kTestBank);
    seq.next(0);
    seq.next(0);
    seq.reset();
    CHECK(seq.spokenPosition() == -1);
    CHECK(seq.nextPosition() == 0);
    CHECK(seq.next(0) == 5);
}

static void testSequencerPhraseChangeStartsFromTop() {
    PhraseSequencer seq(&kTestBank);
    seq.next(0);
    seq.next(0);
    CHECK(seq.next(1) == 1);  // new phrase starts at its first word
    CHECK(seq.next(1) == 2);
    CHECK(seq.next(0) == 5);  // and switching back starts that one over too
    CHECK(seq.next(7) == 1);  // out-of-range phrase clamps to the last
}

// Phrase mode end to end through Voice, including RESET + TRIG in the same
// block (clock and reset on one step): reset applies first, so word 1 speaks.
static void testScanMode() {
    PhraseSequencer seq(&kTestBank);
    CHECK(seq.scan(0, 0) == 5);
    CHECK(seq.scan(0, 2) == 7);
    CHECK(seq.spokenPosition() == 2);
    CHECK(seq.scan(0, 3) == 5);   // wraps past the end
    CHECK(seq.scan(0, -1) == 7);  // and below zero
    seq.cue(1, 1);
    CHECK(seq.phrase() == 1 && seq.nextPosition() == 1);
    CHECK(seq.scan(1, 1) == 2);
}

static void testTuringLockedLoopRepeats() {
    for (int len : {2, 5, 8, 16}) {
        PhraseSequencer seq(&kTestBank);
        seq.seed(12345u + len);
        std::vector<int> first;
        for (int i = 0; i < len; ++i) first.push_back(seq.turing(0, 0.f, len));
        for (int i = 0; i < 3 * len; ++i) CHECK(seq.turing(0, 0.f, len) == first[i % len]);
        // RESET part-way: the next trigger plays the loop's first step again.
        seq.turing(0, 0.f, len);
        seq.turing(0, 0.f, len);
        seq.reset();
        CHECK(seq.turing(0, 0.f, len) == first[0]);
        CHECK(seq.turingRegister().stepInLoop() == 1 % len);
    }
}

static void testTuringRegisterRotatesAndFlips() {
    TuringRegister r;
    r.seed(99u);
    const uint16_t start = r.bits() & 0xFF;
    for (int i = 0; i < 8; ++i) r.step(0.f, 8);
    CHECK((r.bits() & 0xFF) == start);  // locked: 8 steps = back where it started
    for (int i = 0; i < 3; ++i) r.step(0.f, 8);
    r.rewind();
    CHECK((r.bits() & 0xFF) == start);
    // flip probability 1 inverts the wrapping bit every step: after one full
    // loop every bit is inverted.
    for (int i = 0; i < 8; ++i) r.step(1.f, 8);
    CHECK((r.bits() & 0xFF) == (~start & 0xFF));
}

static void testTuringFullChangeIsRandom() {
    // CHANGE 1 (flip 0.5) over a 12-word pool: every word turns up, and the
    // sequence doesn't settle into the locked loop.
    static uint16_t pool[12];
    for (int i = 0; i < 12; ++i) pool[i] = static_cast<uint16_t>(i);
    const Phrase big[] = {{"pool", pool, 12}};
    const Bank bigBank = Bank::fromArrays(nullptr, 0, big, 1);
    PhraseSequencer seq(&bigBank);
    seq.seed(7u);
    int seen[12] = {};
    int repeatsOfLoop = 0;
    std::vector<int> words;
    for (int i = 0; i < 2000; ++i) words.push_back(seq.turing(0, 1.f, 8));
    for (int w : words) seen[w]++;
    for (int i = 0; i < 12; ++i) CHECK(seen[i] > 40);  // ~167 each
    for (size_t i = 8; i < words.size(); ++i) repeatsOfLoop += words[i] == words[i - 8];
    CHECK(repeatsOfLoop < 600);  // a locked loop would repeat all 1992
}

static void testResolveSelection() {
    Settings s;
    s.word = 3;
    s.phrase = 1;
    s.change = 0.4f;
    s.mode = Mode::Word;
    Selection r = resolveSelection(Bank::builtin(), s, 2, 2.f / 12.f);
    CHECK(r.selected == 5 && r.cvOffset == 2);
    s.mode = Mode::Phrase;
    r = resolveSelection(Bank::builtin(), s, 1, 1.f / 12.f);
    CHECK(r.selected == wrapIndex(2, kNumPhrases) && r.cvOffset == 1);
    s.mode = Mode::Scan;
    r = resolveSelection(Bank::builtin(), s, 4, 4.f / 12.f);
    CHECK(r.selected == 1 && r.position == 4 && r.cvOffset == 0);  // CV moves the word, not the phrase
    s.mode = Mode::Turing;
    r = resolveSelection(Bank::builtin(), s, 0, 0.f);
    CHECK(std::fabs(r.change - 0.4f) < 1e-6f && r.selected == 1);
    r = resolveSelection(Bank::builtin(), s, 0, 2.5f);
    CHECK(std::fabs(r.change - 0.9f) < 1e-6f);  // 5 V = full range
    r = resolveSelection(Bank::builtin(), s, 0, 10.f);
    CHECK(r.change == 1.f);
    r = resolveSelection(Bank::builtin(), s, 0, -5.f);
    CHECK(r.change == 0.f);
}

static void testVoicePhraseMode() {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    in.mode = Mode::Phrase;
    in.phrase = 0;
    VoiceOutputs outs;
    float s;
    const Phrase& p = kPhrases[0];
    for (int i = 0; i < p.length + 1; ++i) {
        in.trig = true;
        v.process(in, &s, 1, outs);
        CHECK(v.currentWord() == p.words[i % p.length]);
    }
    in.trig = true;
    in.reset = true;
    v.process(in, &s, 1, outs);
    CHECK(v.currentWord() == p.words[0]);
    CHECK(v.sequencer().spokenPosition() == 0);
}

// Word mode ignores the sequencer: RESET changes nothing, TRIG repeats the word.
static void testVoiceWordModeIgnoresReset() {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    in.word = 4;
    VoiceOutputs outs;
    float s;
    in.trig = true;
    v.process(in, &s, 1, outs);
    in.reset = true;
    v.process(in, &s, 1, outs);
    CHECK(v.currentWord() == 4);
}

static void testRetriggerSwitchesWord() {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    VoiceOutputs outs;
    float s;
    in.word = 0;
    in.trig = true;
    v.process(in, &s, 1, outs);
    CHECK(v.currentWord() == 0);
    in.word = 3;
    v.process(in, &s, 1, outs);
    CHECK(v.currentWord() == 3);
    CHECK(v.speaking());
    in.word = 999;  // out of range clamps to the last word
    v.process(in, &s, 1, outs);
    CHECK(v.currentWord() == kNumWords - 1);
}

// TRIG set to SKIP: triggers during a word change nothing and aren't
// remembered; the next one after the word speaks the next word.
static void testTrigSkip() {
    for (Mode mode : {Mode::Phrase, Mode::Turing}) {
        Voice v, clean;  // `clean` only gets the triggers that should count
        for (Voice* x : {&v, &clean}) {
            x->setSampleRate(kRate);
            x->seed(5u);
        }
        VoiceInputs in;
        in.mode = mode;
        in.change = 0.5f;
        in.trigSkip = true;
        VoiceOutputs outs, cleanOuts;
        float a, b;
        for (int word = 0; word < 4; ++word) {
            int i = 0;
            do {
                VoiceInputs ci = in;
                in.trig = i % 1000 == 0;  // a clock much faster than the words
                ci.trig = i == 0;
                v.process(in, &a, 1, outs);
                clean.process(ci, &b, 1, cleanOuts);
                CHECK(a == b && outs.eow == cleanOuts.eow);
            } while (++i < 5 * kRate && !outs.eow);
            CHECK(i > 1000 && outs.eow);
            in.trig = false;
            for (int k = 0; k < 500; ++k) {  // silence: the skipped ones don't fire late
                v.process(in, &a, 1, outs);
                clean.process(in, &b, 1, cleanOuts);
                CHECK(!v.speaking());
            }
            CHECK(v.currentWord() == clean.currentWord());
            CHECK(v.sequencer().spokenPosition() == clean.sequencer().spokenPosition());
        }
    }
    // RESET still counts during a word.
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    in.mode = Mode::Phrase;
    in.trigSkip = true;
    VoiceOutputs outs;
    float s;
    in.trig = true;
    v.process(in, &s, 1, outs);
    CHECK(v.sequencer().nextPosition() == 1);
    in.reset = true;  // with a trigger that gets skipped
    v.process(in, &s, 1, outs);
    CHECK(v.speaking() && v.sequencer().nextPosition() == 0);
}

// EOW patched back into TRIG (one-sample cable delay, as in Rack): after one
// kick-start trigger the voice must keep speaking word after word.
static void eowToTrigLoop(bool trigSkip) {
    Voice v;
    v.setSampleRate(kRate);
    VoiceInputs in;
    in.trigSkip = trigSkip;
    VoiceOutputs outs;
    in.trig = true;  // the SPEAK button press
    int eows = 0, silentSamples = 0;
    for (int i = 0; i < 3 * kRate; ++i) {
        float s;
        v.process(in, &s, 1, outs);
        in.trig = outs.eow;  // the patch cable
        eows += outs.eow;
        if (!v.speaking()) ++silentSamples;
    }
    const float wordSeconds = static_cast<float>(kWords[0].frames) * 0.025f;
    CHECK(eows >= static_cast<int>(3.f / wordSeconds) - 1);
    CHECK(silentSamples <= eows);  // at most one gap sample per word boundary
}
static void testEowToTrigLoopSustains() {
    eowToTrigLoop(false);
    eowToTrigLoop(true);
}


// ---- display and menu -----------------------------------------------------

static void testFramebufferLayout() {
    Framebuffer fb;
    fb.setPixel(3, 10);
    CHECK(fb.pixel(3, 10));
    CHECK(fb.data()[1 * 128 + 3] == (1u << 2));  // SSD1306 page order
    fb.setPixel(3, 10, false);
    CHECK(!fb.pixel(3, 10));
    fb.setPixel(-1, 0);
    fb.setPixel(128, 64);  // off-screen: ignored
    int lit = 0;
    for (int i = 0; i < Framebuffer::kBytes; ++i) lit += fb.data()[i] != 0;
    CHECK(lit == 0);

    CHECK(Framebuffer::textWidth("") == 0);
    CHECK(Framebuffer::textWidth("AB") == 11);
    CHECK(Framebuffer::textWidth("AB", 2) == 22);
    CHECK(fb.drawText(0, 0, "a") == 5);
    CHECK(fb.pixel(1, 0) && fb.pixel(0, 1) && !fb.pixel(0, 0));  // lowercase drawn as 'A'
    int outside = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 128; ++x) outside += fb.pixel(x, y) && (x >= 5 || y >= 7);
    CHECK(outside == 0);
}

static void testUiNavigation() {
    Ui ui;
    CHECK(ui.screen() == Ui::Screen::Main);
    ui.turn(-1);
    CHECK(ui.settings().word == kNumWords - 1);  // wraps
    ui.turn(2);
    CHECK(ui.settings().word == 1);

    ui.back();  // main screen: Back steps through the modes
    CHECK(ui.settings().mode == Mode::Phrase);
    ui.turn(1);
    CHECK(ui.settings().phrase == 1 && ui.settings().word == 1);  // each mode keeps its own selection
    ui.back();
    CHECK(ui.settings().mode == Mode::Scan);
    ui.turn(1);
    CHECK(ui.settings().phrase == 2);  // Scan and Turing pick a phrase too
    ui.turn(-1);
    ui.back();
    CHECK(ui.settings().mode == Mode::Turing);
    ui.back();
    CHECK(ui.settings().mode == Mode::Word);

    ui.push();
    CHECK(ui.screen() == Ui::Screen::Menu && !ui.editing());
    ui.turn(-5);
    CHECK(ui.cursor() == 0);  // clamps, doesn't wrap
    ui.turn(10);
    CHECK(ui.cursor() == Ui::kNumItems - 1);
    CHECK(ui.cursor() == Ui::kItemTune);
    ui.push();  // TUNE: 1 cent a click, clamps to +/-50
    ui.turn(6);
    CHECK(ui.settings().tune == 6);
    ui.turn(-200);
    CHECK(ui.settings().tune == -50);
    ui.turn(200);
    CHECK(ui.settings().tune == 50);
    ui.push();
    ui.turn(-1);
    CHECK(ui.cursor() == Ui::kItemLength);
    ui.push();  // LENGTH clamps to 2..16
    ui.turn(-20);
    CHECK(ui.settings().length == TuringRegister::kMinLength);
    ui.turn(30);
    CHECK(ui.settings().length == TuringRegister::kMaxLength);
    ui.turn(-8);
    CHECK(ui.settings().length == 8);
    ui.push();
    ui.turn(-1);
    CHECK(ui.cursor() == Ui::kItemChange);
    ui.push();
    ui.turn(5);
    CHECK(std::fabs(ui.settings().change - 0.25f) < 1e-4f);
    ui.turn(-10);
    CHECK(ui.settings().change == 0.f);
    ui.push();
    ui.turn(-1);
    CHECK(ui.cursor() == Ui::kItemChirp);

    ui.push();
    CHECK(ui.editing());
    ui.turn(-3);
    CHECK(std::fabs(ui.settings().chirp - 0.35f) < 1e-4f);
    ui.turn(20);
    CHECK(ui.settings().chirp == 1.f);  // clamps at 100%
    ui.push();
    CHECK(!ui.editing());

    ui.turn(-1);
    CHECK(ui.cursor() == Ui::kItemTrig);
    ui.push();  // TRIG: right = SKIP, left = CUT
    CHECK(!ui.settings().trigSkip);
    ui.turn(1);
    CHECK(ui.settings().trigSkip);
    ui.turn(1);
    CHECK(ui.settings().trigSkip);
    ui.turn(-1);
    CHECK(!ui.settings().trigSkip);
    ui.push();

    ui.turn(-1);
    ui.push();
    ui.turn(1);
    CHECK(ui.settings().mode == Mode::Phrase);  // Mode item steps per detent
    ui.turn(2);
    CHECK(ui.settings().mode == Mode::Turing);
    ui.turn(-2);
    CHECK(ui.settings().mode == Mode::Phrase);
    ui.back();
    CHECK(!ui.editing() && ui.screen() == Ui::Screen::Menu);
    ui.back();
    CHECK(ui.screen() == Ui::Screen::Main);
    ui.turn(1);
    CHECK(ui.settings().phrase == 2);  // the encoder selects again

    ui.settings().word = kNumWords + 3;
    ui.settings().chirp = 0.523f;
    ui.clampSettings();
    CHECK(ui.settings().word == 3);
    CHECK(std::fabs(ui.settings().chirp - 0.5f) < 1e-4f);
}

static void testSelectCvHysteresis() {
    SelectCv cv;
    const float semi = 1.f / 12.f;
    CHECK(cv.process(0.6f * semi) == 0);   // inside the hysteresis band
    CHECK(cv.process(0.7f * semi) == 1);
    CHECK(cv.process(0.4f * semi) == 1);   // stays until clearly past the boundary
    CHECK(cv.process(0.3f * semi) == 0);
    CHECK(cv.process(3.f) == 36);
    CHECK(cv.process(-1.f) == -12);
    CHECK(cv.process(-1.f + 0.6f * semi) == -12);
}

// Every screen state draws without running off its arrays, and the spoken
// word is drawn inverted (a filled box).
static void testUiRendersAllStates() {
    Ui ui;
    Framebuffer fb;
    UiStatus st;
    for (int w = 0; w < kNumWords; ++w) {
        st.selected = w;
        st.speaking = true;
        st.speakingWord = w;
        ui.render(fb, st);
    }
    ui.back();  // Phrase mode
    int boxes = 0;
    for (int p = 0; p < kNumPhrases; ++p) {
        for (int pos = 0; pos < kPhrases[p].length; ++pos) {
            st = UiStatus{};
            st.selected = st.seqPhrase = p;
            st.speaking = true;
            st.spokenPos = pos;
            st.nextPos = (pos + 1) % kPhrases[p].length;
            ui.render(fb, st);
            // A lit run at least as wide as the spoken word means its box was drawn.
            const int need = Framebuffer::textWidth(kWords[kPhrases[p].words[pos]].name) + 2;
            bool found = false;
            for (int y = 11; y < 64 && !found; ++y) {
                int run = 0;
                for (int x = 0; x < 128 && !found; ++x) {
                    run = fb.pixel(x, y) ? run + 1 : 0;
                    found = run >= need;
                }
            }
            boxes += found;
        }
    }
    int total = 0;
    for (int p = 0; p < kNumPhrases; ++p) total += kPhrases[p].length;
    CHECK(boxes == total);

    ui.back();  // Scan: the CV position is underlined before the trigger
    st = UiStatus{};
    st.selected = st.seqPhrase = 0;
    st.nextPos = 1;
    ui.render(fb, st);
    CHECK(fb.pixel(0, 9));
    ui.back();  // Turing: the loop row at the bottom, 1 bits filled
    st = UiStatus{};
    st.selected = st.seqPhrase = 0;
    st.nextPos = -1;
    st.turingLength = 16;
    st.turingBits = 0x8001;   // first and last cells lit
    st.sel.change = 0.5f;
    ui.render(fb, st);
    CHECK(fb.pixel(8, 59) && fb.pixel(117, 59));  // cells 0 and 15 (x0 = 8, 7 px pitch)
    CHECK(!fb.pixel(15 + 3, 59));                  // cell 1 is a 0: only its underline
    ui.back();  // back to Word

    ui.push();
    ui.render(fb, st);
    CHECK(fb.pixel(0, 9));  // menu header rule
}

// ---- Bank images --------------------------------------------------------------

// The built-in vocabulary written as an image reads back identically.
static void testBankRoundTrip() {
    const Bank& src = Bank::builtin();
    const std::vector<uint8_t> img = writeBank(src);
    CHECK(!img.empty() && img.size() % 4 == 0);
    Bank b;
    CHECK(Bank::open(img.data(), img.size(), b) == BankStatus::Ok);
    CHECK(b.isImage() && b.imageSize() == img.size());
    CHECK(b.numWords() == src.numWords() && b.numPhrases() == src.numPhrases());
    for (int i = 0; i < src.numWords(); ++i) {
        const LpcWord a = src.word(i), c = b.word(i);
        CHECK(std::strcmp(a.name, c.name) == 0);
        CHECK(a.bytes == c.bytes && a.frames == c.frames && a.medianPeriod == c.medianPeriod);
        CHECK(std::memcmp(a.data, c.data, a.bytes) == 0);
    }
    for (int i = 0; i < src.numPhrases(); ++i) {
        const Phrase a = src.phrase(i), c = b.phrase(i);
        CHECK(std::strcmp(a.text, c.text) == 0 && a.length == c.length);
        for (int k = 0; k < a.length; ++k) CHECK(a.words[k] == c.words[k]);
    }
    CHECK(b.findWord("HELLO") == src.findWord("HELLO") && b.findWord("HELLO") >= 0);
    CHECK(b.findWord("NOT A WORD") == -1);
    CHECK(b.findPhrase(src.phrase(1).text) == 1);
    // A region larger than the image (a whole flash area) is fine.
    std::vector<uint8_t> region(img);
    region.resize(img.size() + 4096, 0xFF);
    CHECK(Bank::open(region.data(), region.size(), b) == BankStatus::Ok);
}

// Damaged or foreign data is rejected, never read out of bounds.
static void testBankRejectsBadImages() {
    const std::vector<uint8_t> good = writeBank(Bank::builtin());
    Bank b;
    CHECK(Bank::open(good.data(), 10, b) == BankStatus::TooSmall);
    CHECK(Bank::open(good.data(), good.size() - 1, b) == BankStatus::TooSmall);
    std::vector<uint8_t> erased(4096, 0xFF);  // blank flash
    CHECK(Bank::open(erased.data(), erased.size(), b) == BankStatus::BadMagic);
    CHECK(b.empty());  // unchanged on failure

    std::vector<uint8_t> v = good;
    v[4] = 2;  // future version
    CHECK(Bank::open(v.data(), v.size(), b) == BankStatus::BadVersion);
    // Every single-bit flip after the CRC field is caught.
    int caught = 0, tried = 0;
    for (size_t i = 16; i < good.size(); i += 7) {
        v = good;
        v[i] ^= 0x10;
        ++tried;
        caught += Bank::open(v.data(), v.size(), b) != BankStatus::Ok;
    }
    CHECK(caught == tried);

    // A bad offset with a matching CRC (a buggy writer) is still caught.
    auto resign = [](std::vector<uint8_t>& x) {
        const uint32_t c = crc32(x.data() + 16, x.size() - 16);
        for (int i = 0; i < 4; ++i) x[12 + i] = static_cast<uint8_t>(c >> (8 * i));
    };
    v = good;
    v[32 + 4] = 0xF0; v[32 + 5] = 0xFF; v[32 + 6] = 0xFF;  // word 0 data offset far outside
    resign(v);
    CHECK(Bank::open(v.data(), v.size(), b) == BankStatus::BadWord);
    v = good;
    const uint32_t phraseTable = v[24] | (v[25] << 8) | (v[26] << 16) | (v[27] << 24);
    const uint32_t list = v[phraseTable + 4] | (v[phraseTable + 5] << 8) | (v[phraseTable + 6] << 16) |
                          (v[phraseTable + 7] << 24);
    v[list] = 0xFF; v[list + 1] = 0xFF;  // word index 65535
    resign(v);
    CHECK(Bank::open(v.data(), v.size(), b) == BankStatus::BadPhrase);

    CHECK(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u);  // standard check value
}

// Voice and UI work on a loaded bank, and switching banks is safe mid-word.
static void testVoiceAndUiUseLoadedBank() {
    // A two-word bank: HELLO and ZERO from the built-in vocabulary, one phrase.
    const Bank& bi = Bank::builtin();
    const LpcWord words[] = {bi.word(bi.findWord("HELLO")), bi.word(bi.findWord("ZERO"))};
    static const uint16_t list[] = {1, 0, 1};
    const Phrase phrases[] = {{"ZERO HELLO ZERO", list, 3}};
    const std::vector<uint8_t> img = writeBank(Bank::fromArrays(words, 2, phrases, 1));
    Bank b;
    CHECK(Bank::open(img.data(), img.size(), b) == BankStatus::Ok);

    Voice v;
    v.setSampleRate(kRate);
    std::vector<float> out(256);
    VoiceOutputs o;
    VoiceInputs in;
    in.trig = true;
    in.word = 0;
    v.process(in, out.data(), 256, o);  // speaking a built-in word
    CHECK(v.speaking());
    v.setBank(&b);
    CHECK(!v.speaking() && v.currentWord() == -1);  // stopped: the old bank may go
    in.mode = Mode::Phrase;
    in.phrase = 0;
    v.process(in, out.data(), 256, o);
    CHECK(v.currentWord() == 1);
    v.process(in, out.data(), 256, o);
    CHECK(v.currentWord() == 0);
    in.word = 99;  // out of range for this bank: clamps
    in.mode = Mode::Word;
    v.process(in, out.data(), 256, o);
    CHECK(v.currentWord() == 1);

    Ui ui;
    ui.settings().word = 40;
    ui.settings().phrase = 7;
    BankLibrary lib;
    lib.add(b);
    ui.setLibrary(&lib);
    CHECK(&ui.bank() == &lib[0]);
    CHECK(ui.settings().word == 0 && ui.settings().phrase == 0);  // 40 % 2, 7 % 1
    Framebuffer fb;
    UiStatus st;
    ui.render(fb, st);
    ui.settings().mode = Mode::Phrase;
    ui.render(fb, st);
    const Selection sel = resolveSelection(b, ui.settings(), 3, 0.25f);
    CHECK(sel.selected == 0);  // one phrase: every offset wraps to it
    v.setBank(nullptr);        // back to built-in
    CHECK(&v.bank() == &Bank::builtin());
}

// Recordings at any rate: a 1 kHz tone keeps its level and pitch, a 5 kHz
// tone (above 8 kHz Nyquist) is filtered out instead of aliasing to 3 kHz.
static void testResampleTo8k() {
    for (int rate : {16000, 22050, 44100, 48000, 96000}) {
        auto tone = [rate](float hz) {
            std::vector<float> x(rate / 2);
            for (size_t i = 0; i < x.size(); ++i) x[i] = std::sin(6.2831853f * hz * static_cast<float>(i) / rate);
            return x;
        };
        auto rmsMiddle = [](const std::vector<float>& y) {
            double s = 0;
            const size_t a = y.size() / 4, b = 3 * y.size() / 4;
            for (size_t i = a; i < b; ++i) s += static_cast<double>(y[i]) * static_cast<double>(y[i]);
            return static_cast<float>(std::sqrt(s / static_cast<double>(b - a)));
        };
        const std::vector<float> pass = resampleTo8k(tone(1000.f), rate);
        CHECK(std::abs(static_cast<int>(pass.size()) - 4000) <= 1);
        CHECK(std::fabs(rmsMiddle(pass) - 0.7071f) < 0.02f);
        int crossings = 0;  // 1 kHz over the middle 0.25 s = 250 upward crossings
        for (size_t i = 1000; i < 3000; ++i) crossings += pass[i - 1] < 0.f && pass[i] >= 0.f;
        CHECK(std::abs(crossings - 250) <= 1);
        if (rate >= 16000) CHECK(rmsMiddle(resampleTo8k(tone(5000.f), rate)) < 0.01f);  // -37 dB or better
    }
    const std::vector<float> same = {0.1f, -0.2f, 0.3f};
    CHECK(resampleTo8k(same, 8000) == same);
}

// Several banks in one library; the BANK menu switches between them.
// A flash region: writing only clears bits, as on the chip.
struct FakeFlash {
    std::vector<uint8_t> v = std::vector<uint8_t>(store::kRegionSize, 0xFF);
    int erases = 0;
    const uint8_t* data() const { return v.data(); }
    void eraseSector(uint32_t at) {
        CHECK(at % store::kSectorSize == 0);
        std::fill(v.begin() + at, v.begin() + at + store::kSectorSize, 0xFF);
        ++erases;
    }
    // `bytes` < 256: the power fails part way through the write.
    void save(const Settings& s, const BankLibrary& lib, uint32_t bytes = store::kRecordSize) {
        uint8_t r[store::kRecordSize];
        encodeSettings(s, lib, data(), r);
        const StoreSlot slot = nextSlot(data());
        if (slot.erase) eraseSector(slot.offset);
        for (uint32_t i = 0; i < bytes; ++i) v[slot.offset + i] &= r[i];
    }
    Settings load(const BankLibrary& lib) const {
        const uint8_t* r = findSettings(data());
        CHECK(r != nullptr);
        return r ? decodeSettings(r, lib) : Settings{};
    }
};

static void testSettingsStore() {
    const Bank& bi = Bank::builtin();
    const LpcWord few[] = {bi.word(3), bi.word(4), bi.word(5)};
    const std::vector<uint8_t> tiny = writeBank(Bank::fromArrays(few, 3, nullptr, 0), "TINY");
    BankLibrary lib;
    CHECK(lib.addImage(tiny.data(), tiny.size()) == BankStatus::Ok && lib.add(bi));

    FakeFlash f;
    CHECK(findSettings(f.data()) == nullptr);
    CHECK(nextSlot(f.data()).offset == 0 && !nextSlot(f.data()).erase);

    Settings s;
    s.bank = 1; s.mode = Mode::Turing; s.word = 7; s.phrase = 2; s.chirp = 0.35f; s.change = 0.95f; s.length = 13; s.tune = -1; s.trigSkip = true;
    f.save(s, lib);
    CHECK(sameSettings(f.load(lib), s));

    // Every 5% step survives.
    for (int i = 0; i <= 20; ++i) {
        Settings p = s;
        p.chirp = p.change = 0.05f * static_cast<float>(i);
        FakeFlash g;
        g.save(p, lib);
        CHECK(sameSettings(g.load(lib), p));
    }

    for (int cents : {-50, -7, 0, 6, 50}) {
        Settings p = s;
        p.tune = cents;
        FakeFlash g;
        g.save(p, lib);
        CHECK(g.load(lib).tune == cents);
    }
    {   // Records from before TUNE and TRIG existed have 0xFF there.
        uint8_t old[store::kRecordSize];
        encodeSettings(s, lib, f.data(), old);
        old[80] = old[81] = 0xFF;
        CHECK(decodeSettings(old, lib).tune == 0);
        CHECK(!decodeSettings(old, lib).trigSkip);
    }

    // Many saves: always the newest, and an erase only once per sector.
    for (int i = 0; i < 1000; ++i) {
        s.word = i % bi.numWords();
        f.save(s, lib);
        CHECK(sameSettings(f.load(lib), s));
    }
    CHECK(f.erases >= 58 && f.erases <= 63);

    // A power cut at any byte of the write, in any slot, keeps the save before it.
    FakeFlash c;
    c.save(s, lib);
    for (int slot = 0; slot < 70; ++slot) {
        for (uint32_t cut : {0u, 1u, 9u, 100u, 251u, 255u}) {
            FakeFlash t = c;
            Settings n = s;
            n.word = (s.word + 1) % bi.numWords();
            t.save(n, lib, cut);
            FakeFlash whole = c;
            whole.save(n, lib);
            // (Missing bytes that were 0xFF anyway leave a complete record.)
            CHECK(sameSettings(t.load(lib), t.v == whole.v ? n : s));
            t.save(n, lib);  // and the next save works
            CHECK(sameSettings(t.load(lib), n));
        }
        s.word = (s.word + 1) % bi.numWords();
        c.save(s, lib);
    }

    // Erasing the stale sectors (at power-up) keeps the newest record.
    for (uint32_t i = 0; i < store::kSectors; ++i)
        if (sectorIsStale(c.data(), i)) c.eraseSector(i * store::kSectorSize);
    CHECK(sameSettings(c.load(lib), s));
    for (uint32_t i = 0; i < store::kSectors; ++i) CHECK(!sectorIsStale(c.data(), i));

    // Other banks loaded since: found by name; a bank that has gone gives the first.
    BankLibrary builtinOnly, tinyOnly;
    builtinOnly.add(bi);
    tinyOnly.addImage(tiny.data(), tiny.size());
    const Settings moved = c.load(builtinOnly);
    CHECK(moved.bank == 0 && moved.word == s.word && moved.phrase == s.phrase);
    const Settings gone = c.load(tinyOnly);
    CHECK(gone.bank == 0 && gone.word == 0 && gone.phrase == 0 && gone.mode == s.mode && gone.length == 13);

    // Junk in the region isn't settings, and gets erased before use.
    FakeFlash j;
    for (size_t i = 0; i < j.v.size(); ++i) j.v[i] = static_cast<uint8_t>(i * 7);
    CHECK(findSettings(j.data()) == nullptr && nextSlot(j.data()).erase && sectorIsStale(j.data(), 0));
    j.save(s, lib);
    CHECK(sameSettings(j.load(lib), s));
}

static void testCalibration() {
    using Step = CalibrationWizard::Step;
    // An input stage with real parts: a bit off in zero and in scale.
    Calibration real;
    const float dz[] = {-0.011f, 0.007f, -0.015f, 0.02f, 0.003f};
    for (int i = 0; i < kNumCvInputs; ++i) {
        real.zero[i] += dz[i];
        real.gain[i] *= i % 2 ? 1.013f : 0.988f;
    }
    float adc[kNumCvInputs];
    auto patch = [&](int input, float volts) {
        for (int i = 0; i < kNumCvInputs; ++i) adc[i] = real.zero[i] - (i == input ? volts * real.gain[i] : 0.f);
    };

    CalibrationWizard w{Calibration()};
    patch(kCvSpeed, 1.f);  // a cable left in
    w.push(adc);
    CHECK(w.step() == Step::Zero);
    patch(-1, 0.f);
    w.push(adc);
    CHECK(w.step() == Step::Voct && w.reference() == 3);
    w.push(adc);  // nothing patched
    CHECK(w.step() == Step::Voct);
    patch(kCvVoct, 2.f);  // 2 V while it asks for 3
    w.push(adc);
    CHECK(w.step() == Step::Voct);
    w.turn(9);
    CHECK(w.reference() == 4);
    patch(kCvVoct, 4.f);
    w.push(adc);
    CHECK(w.step() == Step::Select);
    patch(kCvSelect, 4.f);
    w.push(adc);
    CHECK(w.step() == Step::Save && !w.finished());
    const Calibration c = w.result();
    for (float v = -4.f; v <= 4.f; v += 0.5f) {
        patch(kCvVoct, v);
        CHECK(std::fabs(c.volts(kCvVoct, adc[kCvVoct]) - v) < 1e-3f);  // about 1 cent
        patch(kCvSelect, v);
        CHECK(std::fabs(c.volts(kCvSelect, adc[kCvSelect]) - v) < 1e-3f);
    }
    CHECK(c.gain[kCvSpeed] == Calibration().gain[kCvSpeed] && c.zero[kCvSpeed] == real.zero[kCvSpeed]);
    w.saved(true);
    CHECK(w.step() == Step::Done && !w.finished());
    w.push(adc);
    CHECK(w.finished());

    // Skipping keeps the scale from before; BACK on the first screen quits.
    CalibrationWizard k(c);
    patch(-1, 0.f);
    k.push(adc);
    k.back();
    k.back();
    CHECK(k.step() == Step::Save && k.result().gain[kCvVoct] == c.gain[kCvVoct]);
    CalibrationWizard q(c);
    q.back();
    CHECK(q.finished() && q.step() == Step::Cancelled);

    // The flash sector: the last good record counts, also after a power cut.
    std::vector<uint8_t> flash(store::kSectorSize, 0xFF);
    Calibration got;
    CHECK(!findCalibration(flash.data(), got) && got.zero[0] == 1.65f);
    for (int n = 0; n < 40; ++n) {
        Calibration x = c;
        x.zero[0] = 1.6f + 0.001f * static_cast<float>(n);
        uint8_t r[store::kRecordSize];
        encodeCalibration(x, r);
        const StoreSlot slot = nextCalibrationSlot(flash.data());
        CHECK(slot.erase == (n > 0 && n % 16 == 0));
        if (slot.erase) std::fill(flash.begin(), flash.end(), 0xFF);
        CHECK(slot.offset % store::kRecordSize == 0 && slot.offset < store::kSectorSize);
        for (uint32_t i = 0; i < store::kRecordSize; ++i) flash[slot.offset + i] &= r[i];
        CHECK(findCalibration(flash.data(), got) && got.zero[0] == x.zero[0] && got.gain[1] == x.gain[1]);
    }
    flash[nextCalibrationSlot(flash.data()).offset] = 'C';  // cut after one byte
    CHECK(findCalibration(flash.data(), got) && got.zero[0] == 1.6f + 0.001f * 39.f);
    CHECK(!nextCalibrationSlot(flash.data()).erase);
}

static void testBankLibrary() {
    const Bank& bi = Bank::builtin();
    CHECK(std::strcmp(bi.name(), "BUILT-IN") == 0);
    const LpcWord two[] = {bi.word(0), bi.word(1)};
    const std::vector<uint8_t> a = writeBank(bi, "CORE");
    const std::vector<uint8_t> b = writeBank(Bank::fromArrays(two, 2, nullptr, 0), "TINY");
    const std::vector<uint8_t> unnamed = writeBank(Bank::fromArrays(two, 1, nullptr, 0));
    CHECK(writeBank(bi, "SIXTEEN CHARS 16").empty());  // name too long
    const std::vector<uint8_t> lib = writeLibrary({a, b, unnamed});
    CHECK(!lib.empty() && lib.size() % 4 == 0);

    BankLibrary l;
    int skipped = -1;
    CHECK(l.addImage(lib.data(), lib.size(), &skipped) == BankStatus::Ok && skipped == 0);
    CHECK(l.count() == 3);
    CHECK(std::strcmp(l[0].name(), "CORE") == 0 && l[0].numWords() == bi.numWords());
    CHECK(std::strcmp(l[1].name(), "TINY") == 0 && l[1].numWords() == 2 && l[1].numPhrases() == 0);
    CHECK(std::strcmp(l[2].name(), "") == 0 && l[2].numWords() == 1);
    CHECK(l.find("TINY") == 1 && l.find("NOPE") == -1);
    CHECK(l.add(bi) && l.count() == 4);

    // A plain bank image is a library of one.
    BankLibrary one;
    CHECK(one.addImage(b.data(), b.size()) == BankStatus::Ok && one.count() == 1);
    // Stale flash after a shorter library is ignored (the table says where banks are).
    std::vector<uint8_t> flash(lib);
    flash.insert(flash.end(), a.begin(), a.end());
    BankLibrary f;
    CHECK(f.addImage(flash.data(), flash.size()) == BankStatus::Ok && f.count() == 3);
    // One damaged bank is skipped, the others still load.
    std::vector<uint8_t> hurt(lib);
    const uint32_t off1 = hurt[24] | (hurt[25] << 8) | (hurt[26] << 16) | (hurt[27] << 24);  // entry 1 offset
    hurt[off1 + 40] ^= 0xFF;
    BankLibrary h;
    CHECK(h.addImage(hurt.data(), hurt.size(), &skipped) == BankStatus::Ok && skipped == 1 && h.count() == 2);
    std::vector<uint8_t> erased(64, 0xFF);
    BankLibrary e;
    CHECK(e.addImage(erased.data(), erased.size()) == BankStatus::BadMagic && e.count() == 0);
    CHECK(writeLibrary({}).empty());

    // The BANK menu item.
    Ui ui;
    ui.setLibrary(&l);
    ui.settings().word = 40;
    ui.push();  // menu, cursor on BANK
    CHECK(ui.cursor() == Ui::kItemBank);
    ui.push();  // edit
    ui.turn(1);
    CHECK(ui.settings().bank == 1 && &ui.bank() == &l[1]);
    CHECK(ui.settings().word == 0);  // 40 wrapped into TINY's 2 words
    ui.turn(3);
    CHECK(ui.settings().bank == 0);  // wraps
    Framebuffer fb;
    ui.render(fb, UiStatus{});
    // Voice follows the UI's bank.
    Voice v;
    v.setSampleRate(kRate);
    v.setBank(&ui.bank());
    CHECK(&v.bank() == &l[0]);
}

// A 300-word phrase (longer than the display's 128-word layout window)
// renders at every position without reading out of range.
static void testLongPhraseDisplay() {
    static uint16_t ids[300];
    for (int i = 0; i < 300; ++i) ids[i] = static_cast<uint16_t>(i % Bank::builtin().numWords());
    const Phrase p[] = {{"LONG", ids, 300}};
    std::vector<LpcWord> words;
    for (int i = 0; i < Bank::builtin().numWords(); ++i) words.push_back(Bank::builtin().word(i));
    const Bank b = Bank::fromArrays(words.data(), static_cast<int>(words.size()), p, 1);
    BankLibrary lib;
    lib.add(b);
    Ui ui;
    ui.setLibrary(&lib);
    ui.settings().mode = Mode::Phrase;
    Framebuffer fb;
    for (int pos : {0, 63, 64, 127, 128, 200, 299}) {
        UiStatus st;
        st.seqPhrase = 0;
        st.speaking = true;
        st.spokenPos = pos;
        st.nextPos = (pos + 1) % 300;
        ui.render(fb, st);
        int lit = 0;
        for (int y = 13; y < 64; ++y)
            for (int x = 0; x < 128; ++x) lit += fb.pixel(x, y);
        CHECK(lit > 50);  // words drawn, including the inverted one
    }
}

int main() {
    struct {
        const char* name;
        void (*fn)();
    } tests[] = {
        {"quantizers round-trip", testQuantizersRoundTrip},
        {"bitstream round-trip", testBitstreamRoundTrip},
        {"Levinson inverts lattice", testLevinsonInvertsLattice},
        {"pitch detector", testPitchDetector},
        {"voicing decision (real frames)", testVoicingDecision},
        {"every word decodes cleanly", testEveryWordDecodesCleanly},
        {"no vowel noise bursts", testNoVowelNoiseBursts},
        {"speed changes duration, not pitch", testSpeedChangesDurationNotPitch},
        {"monotone pitch follows V/Oct", testMonotonePitchFollowsVoct},
        {"chirp keeps loudness", testChirpKeepsLoudness},
        {"formant keeps pitch and duration", testFormantKeepsPitchAndDuration},
        {"formant shifts spectrum", testFormantShiftsSpectrum},
        {"bend changes sound, stays safe", testBendChangesSoundSafely},
        {"carrier sets pitch", testCarrierSetsPitch},
        {"carrier level is normalized", testCarrierLevelIsNormalized},
        {"blend 0 ignores carrier", testBlendZeroIgnoresCarrier},
        {"soft clip shape", testSoftClipShape},
        {"silent until triggered", testSilentUntilTriggered},
        {"reset does not cut word", testResetDoesNotCutWord},
        {"select index (knob + semitone CV)", testSelectIndex},
        {"phrase data is valid", testPhraseDataIsValid},
        {"sequencer advances and wraps", testSequencerAdvancesAndWraps},
        {"sequencer reset", testSequencerReset},
        {"sequencer phrase change starts from top", testSequencerPhraseChangeStartsFromTop},
        {"scan mode", testScanMode},
        {"Turing locked loop repeats (+ reset)", testTuringLockedLoopRepeats},
        {"Turing register rotates and flips", testTuringRegisterRotatesAndFlips},
        {"Turing full CHANGE is random", testTuringFullChangeIsRandom},
        {"selection per mode (SEL CV)", testResolveSelection},
        {"voice phrase mode (+ reset with trig)", testVoicePhraseMode},
        {"voice word mode ignores reset", testVoiceWordModeIgnoresReset},
        {"retrigger switches word", testRetriggerSwitchesWord},
        {"TRIG set to SKIP", testTrigSkip},
        {"EOW -> TRIG loop sustains", testEowToTrigLoopSustains},
        {"framebuffer layout and text", testFramebufferLayout},
        {"UI navigation", testUiNavigation},
        {"SEL CV hysteresis", testSelectCvHysteresis},
        {"UI renders all states", testUiRendersAllStates},
        {"resample to 8 kHz", testResampleTo8k},
        {"bank image round-trip", testBankRoundTrip},
        {"bank library + BANK menu", testBankLibrary},
        {"saved settings (log, power cuts, other banks)", testSettingsStore},
        {"CV calibration (wizard, flash record)", testCalibration},
        {"long phrase display", testLongPhraseDisplay},
        {"bank rejects bad images", testBankRejectsBadImages},
        {"voice and UI use a loaded bank", testVoiceAndUiUseLoadedBank},
    };
    for (auto& t : tests) {
        const int before = g_failures;
        t.fn();
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.name);
    }
    std::printf("%s\n", g_failures ? "TESTS FAILED" : "all tests passed");
    return g_failures ? 1 : 0;
}
