// CVSpeak's DSP core for the browser: the bank maker page (web/app.js) calls
// these through WebAssembly, so its encoder, voice and screens are the module's.
//
// Everything runs on the page's main thread, one call at a time. Results stay
// in static buffers until the next call of the same kind; JavaScript copies
// them out at once.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include <emscripten/emscripten.h>

#include "cvspeak/bank.h"
#include "cvspeak/lpc_encoder.h"
#include "cvspeak/uf2.h"
#include "cvspeak/ui.h"
#include "cvspeak/voice.h"

using namespace cvspeak;

// The page ships no words: the built-in vocabulary is left out of this build.
namespace cvspeak {
const LpcWord kWords[1] = {};
const int kNumWords = 0;
const Phrase kPhrases[1] = {};
const int kNumPhrases = 0;
}  // namespace cvspeak

namespace {

EncodedWord g_word;

struct DraftWord {
    std::string name;
    std::vector<uint8_t> data;
    uint16_t frames;
    float medianPeriod;
};
struct DraftPhrase {
    std::string text;
    std::vector<uint16_t> words;
};
std::vector<DraftWord> g_words;
std::vector<DraftPhrase> g_phrases;
std::vector<std::vector<uint8_t>> g_banks;
std::vector<uint8_t> g_out;

// What the page plays and shows: a bank image, the voice and the screens.
std::vector<uint8_t> g_image;
BankLibrary g_library;
Ui g_ui;
Voice g_voice;
Framebuffer g_screen;
std::vector<float> g_audio;
std::vector<int> g_starts;  // sample where each spoken word starts

const uint8_t* use(const std::vector<uint8_t>& v) { return v.empty() ? nullptr : v.data(); }

}  // namespace

extern "C" {

// ---- encode -------------------------------------------------------------------

// Encodes a mono recording at any rate. Returns the frame count (0 = silent).
EMSCRIPTEN_KEEPALIVE int cv_encode(const float* samples, int n, int rate) {
    g_word = encodeWord(resampleTo8k(std::vector<float>(samples, samples + n), rate));
    return g_word.frames;
}
EMSCRIPTEN_KEEPALIVE const uint8_t* cv_encoded() { return use(g_word.bytes); }
EMSCRIPTEN_KEEPALIVE int cv_encoded_size() { return static_cast<int>(g_word.bytes.size()); }
EMSCRIPTEN_KEEPALIVE float cv_encoded_period() { return g_word.medianPeriod; }

// ---- banks --------------------------------------------------------------------

EMSCRIPTEN_KEEPALIVE void cv_bank_begin() {
    g_words.clear();
    g_phrases.clear();
}
EMSCRIPTEN_KEEPALIVE void cv_bank_word(const char* name, const uint8_t* data, int size, int frames, float period) {
    g_words.push_back({name, std::vector<uint8_t>(data, data + size), static_cast<uint16_t>(frames), period});
}
EMSCRIPTEN_KEEPALIVE void cv_bank_phrase(const char* text, const uint16_t* words, int n) {
    g_phrases.push_back({text, std::vector<uint16_t>(words, words + n)});
}
// Writes the bank to cv_out. Returns its size, 0 if it breaks a limit.
EMSCRIPTEN_KEEPALIVE int cv_bank_finish(const char* name) {
    std::vector<LpcWord> words;
    for (const DraftWord& w : g_words)
        words.push_back({w.name.c_str(), w.data.data(), static_cast<uint16_t>(w.data.size()), w.frames, w.medianPeriod});
    std::vector<Phrase> phrases;
    for (const DraftPhrase& p : g_phrases)
        phrases.push_back({p.text.c_str(), p.words.data(), static_cast<uint16_t>(p.words.size())});
    g_out.clear();
    for (const DraftWord& w : g_words)
        if (w.data.size() > 65535) return 0;
    if (!words.empty())
        g_out = writeBank(Bank::fromArrays(words.data(), static_cast<int>(words.size()), phrases.data(),
                                           static_cast<int>(phrases.size())), name);
    return static_cast<int>(g_out.size());
}
EMSCRIPTEN_KEEPALIVE const uint8_t* cv_out() { return use(g_out); }

// Checks a .cvbank file (a bank or a library). Returns its bank count, or
// minus the BankStatus. A library with a damaged bank counts as damaged.
EMSCRIPTEN_KEEPALIVE int cv_open(const uint8_t* data, int size) {
    static std::vector<uint8_t> image;
    static BankLibrary lib;
    image.assign(data, data + size);
    lib = BankLibrary();
    int skipped = 0;
    const BankStatus st = lib.addImage(image.data(), image.size(), &skipped);
    if (st != BankStatus::Ok) return -static_cast<int>(st);
    if (skipped) return -static_cast<int>(BankStatus::BadCrc);
    g_library = BankLibrary();
    g_ui.setLibrary(nullptr);
    g_voice.setBank(nullptr);
    g_image = image;
    g_library.addImage(g_image.data(), g_image.size());
    return g_library.count();
}
EMSCRIPTEN_KEEPALIVE const char* cv_open_name(int i) { return g_library[i].name(); }
EMSCRIPTEN_KEEPALIVE int cv_open_words(int i) { return g_library[i].numWords(); }
EMSCRIPTEN_KEEPALIVE int cv_open_phrases(int i) { return g_library[i].numPhrases(); }

// Writes one bank of the open file to cv_out, on its own. Returns its size.
EMSCRIPTEN_KEEPALIVE int cv_open_image(int i) {
    g_out = writeBank(g_library[i], g_library[i].name());
    return static_cast<int>(g_out.size());
}

EMSCRIPTEN_KEEPALIVE void cv_library_begin() { g_banks.clear(); }
// Adds every bank of the file last checked with cv_open.
EMSCRIPTEN_KEEPALIVE void cv_library_add_opened() {
    // Rebuild each bank image from the parsed bank: same words, same data.
    for (int i = 0; i < g_library.count(); ++i) g_banks.push_back(writeBank(g_library[i], g_library[i].name()));
}
// Writes the library to cv_out. Returns its size, 0 on an error (over 16 banks).
EMSCRIPTEN_KEEPALIVE int cv_library_finish() {
    g_out = writeLibrary(g_banks);
    return static_cast<int>(g_out.size());
}
// Wraps cv_out as a UF2, into cv_out. Returns its size, 0 if it's too big for the flash.
EMSCRIPTEN_KEEPALIVE int cv_uf2() {
    if (g_out.empty() || g_out.size() > bank::kFlashRegionSize) return 0;
    g_out = makeUf2(g_out, bank::kXipAddress);
    return static_cast<int>(g_out.size());
}

// ---- voice and screens (of the file last opened) ---------------------------------

// Speaks one word (mode 0) or a whole phrase (mode 1), word after word as an
// EOW -> TRIG patch plays it. Returns the sample count.
EMSCRIPTEN_KEEPALIVE int cv_speak(int mode, int index, int rate, float pitch, float speed, float formant, float bend,
                                  float intonation, float chirp) {
    g_audio.clear();
    g_starts.clear();
    if (g_library.count() == 0) return 0;
    const Bank& b = g_library[0];
    if (index < 0 || index >= (mode ? b.numPhrases() : b.numWords())) return 0;
    g_voice = Voice();
    g_voice.setSampleRate(static_cast<float>(rate));
    g_voice.setBank(&b);
    VoiceInputs in;
    in.mode = mode ? Mode::Phrase : Mode::Word;
    (mode ? in.phrase : in.word) = index;
    in.pitch = pitch;
    in.speed = speed;
    in.formant = formant;
    in.bend = bend;
    in.intonation = intonation;
    in.chirp = chirp;
    const int count = mode ? b.phrase(index).length : 1;
    constexpr int kBlock = 32;
    float block[kBlock];
    VoiceOutputs outs;
    for (int w = 0; w < count; ++w) {
        g_starts.push_back(static_cast<int>(g_audio.size()));
        in.trig = true;
        for (int guard = 0; guard < rate * 60 / kBlock; ++guard) {
            g_voice.process(in, block, kBlock, outs);
            in.trig = false;
            g_audio.insert(g_audio.end(), block, block + kBlock);
            if (outs.eow || !g_voice.speaking()) break;
        }
        // Let the last samples ring out before the next word.
        for (int i = 0; i < rate * 6 / 100 / kBlock; ++i) {
            g_voice.process(in, block, kBlock, outs);
            g_audio.insert(g_audio.end(), block, block + kBlock);
        }
    }
    return static_cast<int>(g_audio.size());
}
EMSCRIPTEN_KEEPALIVE const float* cv_audio() { return g_audio.data(); }
EMSCRIPTEN_KEEPALIVE const int* cv_starts() { return g_starts.data(); }
EMSCRIPTEN_KEEPALIVE int cv_start_count() { return static_cast<int>(g_starts.size()); }

// The module's own screen for a word or phrase. `position` is the word being
// spoken in the phrase (0 in Word mode), -1 = idle. Returns 1024 bytes, SH1106 page order.
EMSCRIPTEN_KEEPALIVE const uint8_t* cv_screen(int mode, int index, int position) {
    g_screen.clear();
    if (g_library.count() == 0) return g_screen.data();
    g_ui.setLibrary(&g_library);
    Settings& s = g_ui.settings();
    s.bank = 0;
    s.mode = mode ? Mode::Phrase : Mode::Word;
    (mode ? s.phrase : s.word) = index;
    g_ui.clampSettings();
    const Bank& b = g_library[0];
    UiStatus st;
    st.selected = mode ? s.phrase : s.word;
    st.speaking = position >= 0;
    if (mode && b.numPhrases() > 0) {
        const Phrase p = b.phrase(st.selected);
        st.seqPhrase = st.selected;
        st.spokenPos = position;
        st.nextPos = position + 1 < p.length ? position + 1 : 0;
        if (position >= 0 && position < p.length) st.speakingWord = p.words[position];
    } else if (position >= 0) {
        st.speakingWord = st.selected;
    }
    g_ui.render(g_screen, st);
    return g_screen.data();
}

// A message in the module's font: two small lines around a big one.
EMSCRIPTEN_KEEPALIVE const uint8_t* cv_message(const char* top, const char* big, const char* bottom) {
    g_screen.clear();
    g_screen.drawText(0, 0, top);
    g_screen.hline(0, 9, Framebuffer::kWidth);
    int scale = 4;
    while (scale > 1 && Framebuffer::textWidth(big, scale) > Framebuffer::kWidth) --scale;
    g_screen.drawText((Framebuffer::kWidth - Framebuffer::textWidth(big, scale)) / 2,
                      32 - Framebuffer::kGlyphHeight * scale / 2, big, scale);
    g_screen.drawText((Framebuffer::kWidth - Framebuffer::textWidth(bottom)) / 2, 56, bottom);
    return g_screen.data();
}

}  // extern "C"
