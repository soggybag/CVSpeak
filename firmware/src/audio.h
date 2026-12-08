#pragma once
// Audio on core 1: I2S with the ES8388, the Voice, gates and EOW.

#ifdef CVSPEAK_MCP4725
#include "mcp4725.h"
#endif

namespace cvspeak { class Bank; }

namespace audio {

#ifdef CVSPEAK_MCP4725
// Breadboard: MCP4725 on I2C0, the loop paced by the timer (see mcp4725.h).
constexpr float kSampleRate = mcp4725::kSampleRate;
#else
constexpr float kSampleRate = 48000.f;  // 12 MHz MCLK / 250
#endif

// Starts the I2S state machine (or, with CVSPEAK_MCP4725, the timer-paced
// DAC writes) and launches core 1. The codec (or the DAC) must be set up
// first: the ES8388 is the I2S clock master. `bank` is what the voice speaks;
// it must stay valid for good (the flash bank, or the built-in one).
void start(const cvspeak::Bank* bank);

}  // namespace audio
