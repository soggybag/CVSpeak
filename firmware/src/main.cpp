// CVSpeak firmware: Raspberry Pi Pico 2 + ES8388 + SH1106 OLED.
//
// Core 0: codec setup, controls (1 kHz), UI and display (30 Hz).
// Core 1: audio (audio.cpp), paced by the codec at 48 kHz.
// The sound and the menus come from the same dsp/ core as the VCV plugin.

#include <cmath>
#include <cstdio>

#include "audio.h"
#include "controls.h"
#include "cvspeak/bank.h"
#include "cvspeak/calibration.h"
#include "cvspeak/framebuffer.h"
#include "cvspeak/settings_store.h"
#include "cvspeak/ui.h"
#include "es8388.h"
#include "mcp4725.h"
#include "hardware/clocks.h"
#include "hardware/i2c.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"
#include "pins.h"
#include "oled.h"
#include "shared.h"
#include "storage.h"

Shared g_shared;

namespace {

constexpr uint32_t kDisplayEveryMs = 33;
constexpr uint32_t kReportEveryMs = 1000;
constexpr int kDebounceMs = 3;

// A button counts as pressed or released after kDebounceMs steady scans.
struct Debounce {
    bool state = false;
    int count = 0;
    bool pressedEdge(bool raw) {
        if (raw == state) {
            count = 0;
            return false;
        }
        if (++count < kDebounceMs) return false;
        state = raw;
        count = 0;
        return state;
    }
};

[[maybe_unused]] void startCodecClock() {
    // 12 MHz straight from the crystal: the ES8388's USB mode (48 kHz = MCLK/250).
    clock_gpio_init(pins::kCodecMclk, CLOCKS_CLK_GPOUT0_CTRL_AUXSRC_VALUE_XOSC_CLKSRC, 1.f);
}

// Waits until BACK and the encoder push are both up, for good.
[[maybe_unused]] void waitForRelease(controls::Readings& r) {
    for (int steady = 0; steady < 30; ++steady) {
        controls::scan(r);
        if (r.back || r.encoderPush) steady = 0;
        sleep_ms(1);
    }
}

// BACK held at power-up: the calibration screens (cvspeak/calibration.h).
// Runs before core 1 starts, so there's no audio, and flash writes are simple.
[[maybe_unused]] void calibrate(cvspeak::Calibration& cal) {
    controls::Readings r;
    cvspeak::CalibrationWizard wizard(cal);
    cvspeak::Framebuffer fb;
    float adc[cvspeak::kNumCvInputs];
    controls::measureCv(adc, 50);
    wizard.render(fb, adc);
    oled::show(fb.data());
    waitForRelease(r);
    controls::takeEncoderDetents();

    Debounce back, push;
    for (uint32_t ms = 0; !wizard.finished(); ++ms) {
        controls::scan(r);
        wizard.turn(controls::takeEncoderDetents());
        if (push.pressedEdge(r.encoderPush)) {
            controls::measureCv(adc, 2000);  // about 0.1 s
            wizard.push(adc);
        }
        if (back.pressedEdge(r.back)) wizard.back();
        if (wizard.step() == cvspeak::CalibrationWizard::Step::Save) {
            const bool ok = storage::saveCalibration(wizard.result());
            if (ok) cal = wizard.result();
            wizard.saved(ok);
        }
        if (ms % kDisplayEveryMs == 0) {
            controls::measureCv(adc, 50);
            wizard.render(fb, adc);
            oled::show(fb.data());
        }
        sleep_ms(1);
    }
    waitForRelease(r);  // or BACK would change the mode
    controls::takeEncoderDetents();
}

[[maybe_unused]] bool backIsHeld() {
    controls::Readings r;
    for (int i = 0; i < 50; ++i) {
        controls::scan(r);
        if (!r.back) return false;
        sleep_ms(1);
    }
    return true;
}

// Knob and CV mapping, the same as the VCV module (src/CVSpeak.cpp).
Controls mapControls(const controls::Readings& r, const cvspeak::Settings& s, const cvspeak::Selection& sel) {
    Controls c;
    c.pitch = (-2.f + 4.f * r.pitch) + r.voct + static_cast<float>(s.tune) / 1200.f;
    c.speed = std::exp2((-2.f + 4.f * r.speed) + 0.4f * r.speedCv);
    c.formant = (-1.f + 2.f * r.formant) + 0.2f * r.formantCv;
    c.bend = r.bend + 0.1f * r.bendCv;
    c.blend = r.blend;
    c.intonation = r.intonation;
    c.chirp = s.chirp;
    c.bank = s.bank;
    c.mode = s.mode;
    c.selected = sel.selected;
    c.position = sel.position;
    c.change = sel.change;
    c.length = s.length;
    c.trigSkip = s.trigSkip;
    c.carrierPatched = r.carrierPatched;
    return c;
}

}  // namespace

extern "C" char __flash_binary_end;  // linker script: end of the image in flash

int main() {
    stdio_init_all();
#ifdef CVSPEAK_MCP4725
    // Breadboard audio: MCP4725 on I2C0 instead of the ES8388 (no MCLK needed).
    i2c_init(i2c0, mcp4725::kBusHz);
    gpio_set_function(pins::kI2cSda, GPIO_FUNC_I2C);
    gpio_set_function(pins::kI2cScl, GPIO_FUNC_I2C);
    sleep_ms(10);
    const uint8_t dacAddress = mcp4725::init(i2c0);
    const bool codecOk = dacAddress != 0;
    char codecName[24];
    std::snprintf(codecName, sizeof codecName, "MCP4725 at 0x%02x", dacAddress);
#else
    startCodecClock();

    i2c_init(i2c0, 100 * 1000);
    gpio_set_function(pins::kI2cSda, GPIO_FUNC_I2C);
    gpio_set_function(pins::kI2cScl, GPIO_FUNC_I2C);
    sleep_ms(10);
    const bool codecOk = es8388::init(i2c0);
    const char* codecName = "codec";
#endif

    spi_init(spi0, 8 * 1000 * 1000);
    gpio_set_function(pins::kOledSck, GPIO_FUNC_SPI);
    gpio_set_function(pins::kOledMosi, GPIO_FUNC_SPI);
    oled::init(spi0, pins::kOledDc, pins::kOledRes);
#ifdef CVSPEAK_OLED_FRAME
    {  // panel-window test: a 1-pixel frame on rows 0 / 63 and columns 0 / 127
        static uint8_t pages[8 * 128] = {};
        for (int x = 0; x < 128; ++x) {
            pages[x] |= 0x01;              // row 0
            pages[7 * 128 + x] |= 0x80;    // row 63
        }
        for (int p = 0; p < 8; ++p) pages[p * 128] = pages[p * 128 + 127] = 0xFF;
        oled::show(pages);
        for (;;) tight_loop_contents();
    }
#endif

    // Word banks: the library (or single bank) in flash, written by a bank
    // UF2, then the built-in vocabulary last. Read in place through XIP.
    static cvspeak::BankLibrary library;
    const uint32_t flashEnd = PICO_FLASH_SIZE_BYTES;
    const uint32_t region = flashEnd > cvspeak::bank::kFlashOffset ? flashEnd - cvspeak::bank::kFlashOffset : 0;
    int banksSkipped = 0;
    const cvspeak::BankStatus bankStatus = library.addImage(
        reinterpret_cast<const uint8_t*>(cvspeak::bank::kXipAddress), region, &banksSkipped);
    const int flashBanks = library.count();
    library.add(cvspeak::Bank::builtin());
    // The firmware image must end below the calibration, the saved settings and the banks.
    const bool firmwareFits = reinterpret_cast<uintptr_t>(&__flash_binary_end) <= XIP_BASE + cvspeak::store::kCalibrationOffset;

    cvspeak::Ui ui;
    ui.setLibrary(&library);
    if (firmwareFits) storage::begin(ui);  // before core 1 starts

    controls::init();
    cvspeak::Calibration calibration;
    bool calibrated = storage::loadCalibration(calibration);
#ifndef CVSPEAK_BREADBOARD
    if (firmwareFits && backIsHeld()) {
        calibrate(calibration);
        calibrated = storage::loadCalibration(calibration);
    }
#endif
    controls::setCalibration(calibration);
    audio::start(&library);

    cvspeak::Framebuffer fb;
    cvspeak::SelectCv selectCv;
    controls::Readings readings;
    Debounce back, push, speak;

    absolute_time_t next = get_absolute_time();
    uint32_t ms = 0;
    for (;;) {
        next = delayed_by_ms(next, 1);
        sleep_until(next);
        ++ms;

        controls::scan(readings);
        ui.turn(controls::takeEncoderDetents());
        if (push.pressedEdge(readings.encoderPush)) ui.push();
        if (back.pressedEdge(readings.back)) ui.back();
        if (speak.pressedEdge(readings.speak)) g_shared.speakPresses = g_shared.speakPresses + 1;

        if (firmwareFits) storage::tick(ui, g_shared.status.speaking);

        const cvspeak::Settings& s = ui.settings();
        const int cvOffset = selectCv.process(readings.selectCv);
        const cvspeak::Selection sel = cvspeak::resolveSelection(ui.bank(), s, cvOffset, readings.selectCv);
        g_shared.publish(mapControls(readings, s, sel));

        if (ms % kDisplayEveryMs == 0) {
            const Status& st = g_shared.status;
            cvspeak::UiStatus us;
            us.selected = sel.selected;
            us.cvOffset = sel.cvOffset;
            us.sel = sel;
            us.turingBits = st.turingBits;
            us.turingLength = st.turingLength;
            us.speaking = st.speaking;
            us.speakingWord = st.currentWord;
            us.seqPhrase = st.seqPhrase;
            us.spokenPos = st.spokenPos;
            us.nextPos = st.nextPos;
            ui.render(fb, us);
            oled::show(fb.data());
        }

        if (ms % kReportEveryMs == 0) {
            const uint32_t load = g_shared.status.loadPermille;
            std::printf("%s %s, core 1 load %lu.%lu%%", codecName, codecOk ? "ok" : "NOT FOUND",
                        static_cast<unsigned long>(load / 10), static_cast<unsigned long>(load % 10));
#ifdef CVSPEAK_MCP4725
            std::printf(" at %u Hz, late %lu, drops %lu, NACKs %lu", static_cast<unsigned>(audio::kSampleRate),
                        static_cast<unsigned long>(g_shared.status.dacLate),
                        static_cast<unsigned long>(g_shared.status.dacDrops),
                        static_cast<unsigned long>(g_shared.status.dacAborts));
#endif
            const cvspeak::Bank& b = ui.bank();
            std::printf(", bank %d/%d %s (%d words, %d phrases); flash: %d bank%s", s.bank + 1, library.count(),
                        b.name(), b.numWords(), b.numPhrases(), flashBanks, flashBanks == 1 ? "" : "s");
            if (flashBanks == 0) std::printf(" (%s)", cvspeak::bankStatusName(bankStatus));
            if (banksSkipped) std::printf(", %d DAMAGED skipped", banksSkipped);
            if (!firmwareFits) std::printf(", FIRMWARE OVERLAPS THE SETTINGS OR BANKS");
            std::printf("; settings %s; %s", storage::status(), calibrated ? "calibrated" : "not calibrated");
            std::printf("\n");
        }
    }
}
