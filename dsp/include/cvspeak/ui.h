#pragma once
// Display and menu logic, shared by VCV and the firmware: one push encoder
// plus a Back button, drawn into a 128x64 framebuffer.
//
//   Main screen   turn: choose the word or phrase   push: open menu
//                 back: next mode (Word, Phrase, Scan, Turing)
//   Menu          turn: move between settings       push: edit the setting
//                 back: leave the menu
//   Editing       turn: change the value            push / back: done
//
// The UI owns the settings below; the wrapper saves them (patch JSON in VCV,
// flash on the hardware) and feeds them to the Voice. Intonation is a knob,
// not a setting.

#include "cvspeak/framebuffer.h"
#include "cvspeak/sequencer.h"

namespace cvspeak {

constexpr int kMaxTune = 50;  // cents either way

struct Settings {
    int bank = 0;             // index into the bank library (menu: BANK)
    Mode mode = Mode::Word;
    int word = 0;             // selection in Word mode (index into the bank's words)
    int phrase = 0;           // selection in Phrase mode (index into the bank's phrases)
    float chirp = 0.5f;       // excitation character
    float change = 0.f;       // Turing: CHANGE with nothing patched (SEL CV adds to it)
    int length = 8;           // Turing: loop length, 2..16 steps
    int tune = 0;             // fine tuning in cents, added to the pitch
    bool trigSkip = false;    // TRIG while speaking: false = CUT to the new word, true = SKIP the trigger
};

// What the TRIG will act on, from the settings and the SEL CV. Shared so the
// VCV module and the firmware map the CV identically:
//   Word / Phrase  SEL CV moves the selection, one item per semitone
//   Scan           SEL CV is the word position in the phrase, one per semitone
//   Turing         SEL CV adds to CHANGE, 5 V = full range
struct Selection {
    int selected = 0;         // word (Word mode) or phrase (other modes)
    int cvOffset = 0;         // Word / Phrase: shown in the header
    int position = 0;         // Scan
    float change = 0.f;       // Turing, 0..1
};
Selection resolveSelection(const Bank& bank, const Settings& s, int cvOffset, float cvVolts);

// What the voice is doing, for the screens. Filled in by the wrapper.
struct UiStatus {
    int selected = 0;         // item the next TRIG uses: selection + SEL CV, wrapped
    int cvOffset = 0;         // SEL CV offset in items
    bool speaking = false;
    int speakingWord = -1;    // word being spoken (index into the bank's words)
    int seqPhrase = -1;       // the phrase sequencer's state
    int spokenPos = -1;
    int nextPos = 0;          // -1 = not known (Turing)
    Selection sel;            // Scan position and Turing CHANGE, for the header
    uint16_t turingBits = 0;  // Turing register, for the loop display
    int turingLength = 8;
    int turingStep = 0;
};

class Ui {
public:
    enum class Screen : uint8_t { Main, Menu };
    enum Item : uint8_t { kItemBank, kItemMode, kItemTrig, kItemChirp, kItemChange, kItemLength, kItemTune, kNumItems };

    void turn(int detents);
    void push();
    void back();

    Settings& settings() { return settings_; }
    const Settings& settings() const { return settings_; }
    // Keeps the selections in range (e.g. after loading a patch saved with a
    // different vocabulary).
    void clampSettings();

    // The banks the BANK menu item chooses between (default: the built-in
    // bank alone). Must stay valid while in use. Clamps the selections.
    void setLibrary(const BankLibrary* library);
    const BankLibrary& library() const { return *library_; }
    // The selected bank. The wrapper gives the same one to the Voice
    // (compare &ui.bank() with &voice.bank() after each event).
    const Bank& bank() const { return (*library_)[settings_.bank]; }

    Screen screen() const { return screen_; }
    int cursor() const { return cursor_; }
    bool editing() const { return editing_; }

    void render(Framebuffer& fb, const UiStatus& status) const;

private:
    void renderWordMode(Framebuffer& fb, const UiStatus& status) const;
    void renderPhraseMode(Framebuffer& fb, const UiStatus& status) const;
    void renderTuringLoop(Framebuffer& fb, const UiStatus& status) const;
    void renderMenu(Framebuffer& fb) const;
    void editItem(int detents);

    Settings settings_;
    Screen screen_ = Screen::Main;
    int cursor_ = 0;
    bool editing_ = false;
    const BankLibrary* library_ = &builtinLibrary();

    static const BankLibrary& builtinLibrary();
};

}  // namespace cvspeak
