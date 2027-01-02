// Prints the display screens as ASCII art, for checking layouts without Rack.
//   make screens

#include <cstdio>
#include <vector>

#include "cvspeak/bank.h"
#include "cvspeak/calibration.h"
#include "cvspeak/ui.h"

using namespace cvspeak;

static void print(const char* title, const Framebuffer& fb) {
    std::printf("%s\n+", title);
    for (int x = 0; x < Framebuffer::kWidth; ++x) std::putchar('-');
    std::printf("+\n");
    for (int y = 0; y < Framebuffer::kHeight; ++y) {
        std::putchar('|');
        for (int x = 0; x < Framebuffer::kWidth; ++x) std::putchar(fb.pixel(x, y) ? '#' : ' ');
        std::printf("|\n");
    }
    std::putchar('+');
    for (int x = 0; x < Framebuffer::kWidth; ++x) std::putchar('-');
    std::printf("+\n\n");
}

static void show(const char* title, const Ui& ui, const UiStatus& status) {
    Framebuffer fb;
    ui.render(fb, status);
    print(title, fb);
}

static void showCalibration() {
    CalibrationWizard w{Calibration()};
    Framebuffer fb;
    float adc[kNumCvInputs] = {1.32f, 1.68f, 1.68f, 1.68f, 1.68f};
    w.push(adc);
    w.render(fb, adc);
    print("Calibration, a cable left in V/OCT", fb);
    adc[0] = 1.65f;
    w.push(adc);
    adc[0] = 0.663f;
    w.render(fb, adc);
    print("Calibration, V/OCT", fb);
    w.push(adc);
    w.push(adc);
    w.render(fb, adc);
    print("Calibration, nothing in SEL", fb);
    w.back();
    w.saved(true);
    w.render(fb, adc);
    print("Calibration, saved", fb);
}

int main() {
    showCalibration();
    Ui ui;
    UiStatus st;

    const int wide = Bank::builtin().findWord("INITIALIZING");
    ui.settings().word = wide;  // too wide for the large font
    st.selected = 3;
    st.speaking = true;
    st.speakingWord = 3;
    show("Word mode, speaking", ui, st);

    st.selected = wide;
    st.cvOffset = -2;
    st.speaking = false;
    show("Word mode, long word, SEL CV -2", ui, st);

    ui.back();  // -> Phrase mode
    st = UiStatus{};
    st.selected = 6;
    st.seqPhrase = 6;
    st.speaking = true;
    st.spokenPos = 14;
    st.nextPos = 15;
    show("Phrase mode, speaking word 15 of a long phrase", ui, st);

    ui.back();  // -> Scan mode
    ui.settings().phrase = 1;
    st = UiStatus{};
    st.selected = st.seqPhrase = 1;
    st.nextPos = 2;
    show("Scan mode, SEL CV at word 3 (underlined)", ui, st);

    ui.back();  // -> Turing mode
    st = UiStatus{};
    st.selected = st.seqPhrase = 1;
    st.speaking = true;
    st.spokenPos = 1;
    st.nextPos = -1;
    st.sel.change = 0.25f;
    st.turingLength = 8;
    st.turingBits = 0xB4;
    show("Turing mode, CHANGE 25%, 8-step loop", ui, st);
    ui.back();  // -> Word

    ui.push();
    ui.turn(3);
    show("Menu, cursor on Chirp", ui, st);
    ui.push();
    ui.turn(-3);
    show("Menu, editing Chirp", ui, st);
    ui.back();
    ui.turn(10);
    show("Menu, scrolled to the last item", ui, st);

    // BANK: a library of two (the built-in words under the longest name).
    const std::vector<uint8_t> img = writeBank(Bank::builtin(), "NUMBERS STATION");
    Bank named;
    Bank::open(img.data(), img.size(), named);
    BankLibrary lib;
    lib.add(Bank::builtin());
    lib.add(named);
    ui.setLibrary(&lib);
    ui.turn(-10);  // cursor to the top
    ui.push();
    ui.turn(1);
    show("Menu, editing BANK (longest name)", ui, st);
    return 0;
}
