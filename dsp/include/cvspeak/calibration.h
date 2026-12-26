#pragma once
// CV input calibration for the module: what each input stage really does,
// measured by the module's own ADC, and the screens that guide it.
//
// Hold BACK at power-up. Three steps:
//   1  nothing patched (the jacks are then grounded): the zero of all five
//   2  a known voltage into V/OCT: its scale
//   3  the same voltage into SEL: its scale
// SPEED, FORM and BEND keep the design scale: they move knobs, not notes.
//
// No hardware calls here; the firmware measures, and writes the record to
// flash (firmware/src/storage.cpp).

#include <cstdint>

#include "cvspeak/framebuffer.h"
#include "cvspeak/settings_store.h"

namespace cvspeak {

enum CvInput : int { kCvVoct, kCvSelect, kCvSpeed, kCvFormant, kCvBend, kNumCvInputs };

// jack volts = (zero - ADC volts) / gain, for each input.
struct Calibration {
    // The design values (hardware/docs/Pin map.md).
    float zero[kNumCvInputs] = {1.65f, 1.68f, 1.68f, 1.68f, 1.68f};
    float gain[kNumCvInputs] = {0.33f, 0.12f, 0.12f, 0.12f, 0.12f};

    float volts(int input, float adcVolts) const { return (zero[input] - adcVolts) / gain[input]; }
};

namespace store {
// One sector of its own, below the settings. Records follow each other in
// 256-byte slots, and the last good one counts.
constexpr uint32_t kCalibrationOffset = kFlashOffset - kSectorSize;
}  // namespace store

// Reads the last good record. False (and `out` unchanged) if there is none.
bool findCalibration(const uint8_t* sector, Calibration& out);
void encodeCalibration(const Calibration& c, uint8_t (&record)[store::kRecordSize]);
// The slot for the next record; `erase` = the sector is used up.
StoreSlot nextCalibrationSlot(const uint8_t* sector);

class CalibrationWizard {
public:
    enum class Step : uint8_t { Zero, Voct, Select, Save, Done, Cancelled };

    // `current` is what's in use now; a step skipped with BACK keeps its value.
    explicit CalibrationWizard(const Calibration& current) : cal_(current) {}

    // `adc` = averaged ADC volts of every input, taken now.
    void push(const float (&adc)[kNumCvInputs]);
    void back();
    void turn(int detents);     // the reference voltage, 1 V steps
    void saved(bool ok);        // after Step::Save: the record is written, or failed

    Step step() const { return step_; }
    // Leaves the last screen (push or BACK after Done).
    bool finished() const { return finished_ || step_ == Step::Cancelled; }
    const Calibration& result() const { return cal_; }
    int reference() const { return reference_; }

    void render(Framebuffer& fb, const float (&adc)[kNumCvInputs]) const;

private:
    void setGain(int input, float adcVolts, Step next);

    Calibration cal_;
    Step step_ = Step::Zero;
    int reference_ = 3;
    const char* error_ = nullptr;
    int errorInput_ = -1;
    bool ok_ = false, finished_ = false;
};

}  // namespace cvspeak
