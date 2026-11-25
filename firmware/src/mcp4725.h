#pragma once
// MCP4725 12-bit I2C DAC: breadboard audio out while there's no ES8388
// (build with CVSPEAK_MCP4725=ON). Output 0..VDD (3.3 V), mid-scale = silence.
//
// One sample = one "fast write": address + 2 bytes, about 29 bus clocks. At a
// 1 MHz bus that's about 30 us, so the audio rate is 24 kHz (41.7 us). The
// MCP4725 is rated for 400 kHz in fast mode; most parts run at 1 MHz. If yours
// doesn't, build with MCP4725_SLOW=1: 400 kHz bus, 12 kHz audio.

#include <cstdint>

#include "hardware/i2c.h"

namespace mcp4725 {

// The address depends on the chip variant (A0..A3) and the A0 pin: 0x60-0x67.
// init() scans for it, so boards without an A0 pin work as they come.

#ifdef CVSPEAK_MCP4725_SLOW
constexpr uint32_t kBusHz = 400 * 1000;
constexpr float kSampleRate = 12000.f;
#else
constexpr uint32_t kBusHz = 1000 * 1000;
constexpr float kSampleRate = 24000.f;
#endif

// Finds the DAC (0x60-0x67) and writes mid-scale, which also sets the I2C
// target address. Returns the address, or 0 if nothing answered.
uint8_t init(i2c_inst_t* i2c);

// Queues one sample (-1..1) in the I2C TX FIFO without waiting. Returns
// false if the FIFO had no room (the sample is dropped).
bool write(i2c_inst_t* i2c, float x);

// Number of NACKed writes since the last call (DAC missing or bus too fast).
uint32_t takeAborts(i2c_inst_t* i2c);

}  // namespace mcp4725
