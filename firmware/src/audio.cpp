#include "audio.h"

#include <cstdint>
#include <initializer_list>

#include "cvspeak/bank.h"
#include "cvspeak/voice.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/timer.h"
#ifdef CVSPEAK_MCP4725
#include "hardware/i2c.h"
#include "mcp4725.h"
#else
#include "i2s.pio.h"
#endif
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/rand.h"
#include "pins.h"
#include "shared.h"

namespace audio {

namespace {

constexpr int kBlock = 32;            // control values are re-read every block
constexpr int kEowSamples = static_cast<int>(kSampleRate * 0.008f);  // 8 ms trigger (hardware notes: 5-10 ms)

#ifdef CVSPEAK_MCP4725
// Pacing in 1/65536 us steps, so 24 kHz (41.67 us) doesn't drift.
constexpr uint64_t kPeriodQ = static_cast<uint64_t>(1e6 * 65536.0 / static_cast<double>(kSampleRate));
uint64_t nextQ = 0;
uint32_t late = 0;   // samples that started after their due time (timing jitter only)
uint32_t drops = 0;  // samples lost because the I2C TX FIFO was full

// Waits for the next sample time. Returns false if we were already late.
bool waitForSample() {
    if (nextQ == 0) nextQ = static_cast<uint64_t>(time_us_64()) << 16;
    nextQ += kPeriodQ;
    const uint64_t due = nextQ >> 16;
    if (time_us_64() >= due) return false;
    while (time_us_64() < due) tight_loop_contents();
    return true;
}
#else
PIO pio = pio0;
uint sm = 0;
#endif
cvspeak::Voice voice;
const cvspeak::BankLibrary* g_library = nullptr;

[[maybe_unused]] int16_t toPcm(float x) {
    const float s = x * 32767.f;
    return static_cast<int16_t>(s > 32767.f ? 32767.f : (s < -32768.f ? -32768.f : s));
}

void core1Main() {
    flash_safe_execute_core_init();  // lets core 0 pause this core to save settings
    voice.setSampleRate(kSampleRate);
    voice.setBank(&(*g_library)[0]);
    int bank = 0;
    voice.seed(get_rand_32());  // a different Turing loop at each power-up

    bool trigWas = false, resetWas = false;
    uint32_t speakSeen = g_shared.speakPresses;
    int eowLeft = 0;
    uint32_t busyUs = 0, samples = 0;

    for (;;) {
        const Controls c = g_shared.read();
        if (c.bank != bank && c.bank >= 0 && c.bank < g_library->count()) {
            bank = c.bank;
            voice.setBank(&(*g_library)[bank]);  // stops the current word
        }
        cvspeak::VoiceInputs in;
        in.pitch = c.pitch;
        in.speed = c.speed;
        in.intonation = c.intonation;
        in.chirp = c.chirp;
        in.formant = c.formant;
        in.bend = c.bend;
        in.blend = c.blend;
        in.mode = c.mode;
        in.word = c.selected;
        in.phrase = c.selected;
        in.position = c.position;
        in.change = c.change;
        in.length = c.length;
        in.trigSkip = c.trigSkip;

        for (int i = 0; i < kBlock; ++i) {
#ifdef CVSPEAK_MCP4725
            // The timer clocks the loop; there's no audio input.
            if (!waitForSample()) ++late;
            const uint32_t t0 = time_us_32();
            float carrier = 0.f;
#else
            // The codec clocks the loop: one frame in per sample at 48 kHz.
            const uint32_t frame = pio_sm_get_blocking(pio, sm);
            const uint32_t t0 = time_us_32();

            float carrier = static_cast<float>(static_cast<int16_t>(frame >> 16)) / 32768.f;
#endif
            in.carrier = c.carrierPatched ? &carrier : nullptr;

            // Gate stages invert: the pin reads low while the gate is high.
            const bool trig = !gpio_get(pins::kGateTrig);
            const bool reset = !gpio_get(pins::kGateReset);
            const uint32_t presses = g_shared.speakPresses;
            in.trig = (trig && !trigWas) || presses != speakSeen;
            in.reset = reset && !resetWas;
            trigWas = trig;
            resetWas = reset;
            speakSeen = presses;

            float out;
            cvspeak::VoiceOutputs outs;
            voice.process(in, &out, 1, outs);
            in.trig = in.reset = false;

#ifdef CVSPEAK_MCP4725
            if (!mcp4725::write(i2c0, out)) ++drops;
#else
            const int16_t pcm = toPcm(out);
            const uint32_t word = (static_cast<uint32_t>(static_cast<uint16_t>(pcm)) << 16) |
                                  static_cast<uint16_t>(pcm);
            if (!pio_sm_is_tx_fifo_full(pio, sm)) pio_sm_put(pio, sm, word);
#endif

            if (outs.eow) eowLeft = kEowSamples;
            gpio_put(pins::kEowOut, eowLeft > 0);
            if (eowLeft > 0) --eowLeft;

            busyUs += time_us_32() - t0;
            if (++samples == static_cast<uint32_t>(kSampleRate)) {
                g_shared.status.loadPermille = busyUs / 1000u;  // of 1,000,000 us
#ifdef CVSPEAK_MCP4725
                g_shared.status.dacLate = late;
                g_shared.status.dacDrops = drops;
                g_shared.status.dacAborts = mcp4725::takeAborts(i2c0);
                late = drops = 0;
#endif
                busyUs = 0;
                samples = 0;
            }
        }

        const bool speaking = voice.speaking();
        gpio_put(pins::kLedSpeak, speaking);
        Status& st = g_shared.status;
        st.speaking = speaking;
        st.currentWord = voice.currentWord();
        st.seqPhrase = voice.sequencer().phrase();
        st.spokenPos = voice.sequencer().spokenPosition();
        st.nextPos = voice.sequencer().nextPosition();
        st.turingBits = voice.sequencer().turingRegister().bits();
        st.turingLength = voice.sequencer().turingRegister().length();
    }
}

}  // namespace

void start(const cvspeak::BankLibrary* library) {
    g_library = library;
    for (unsigned p : {pins::kGateTrig, pins::kGateReset}) {
        gpio_init(p);
        gpio_set_dir(p, GPIO_IN);
        gpio_pull_up(p);  // the board has 10k pull-ups; this helps on a breadboard (never pull-downs: RP2350-E9)
    }
    for (unsigned p : {pins::kEowOut, pins::kLedSpeak}) {
        gpio_init(p);
        gpio_set_dir(p, GPIO_OUT);
        gpio_put(p, 0);
    }

#ifndef CVSPEAK_MCP4725
    const uint offset = pio_add_program(pio, &i2s_duplex_program);
    sm = pio_claim_unused_sm(pio, true);
    i2s_duplex_program_init(pio, sm, offset, pins::kI2sDout, pins::kI2sDin);
#endif

    multicore_launch_core1(core1Main);
}

}  // namespace audio
