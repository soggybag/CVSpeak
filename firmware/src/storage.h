#pragma once
// Saves the settings to flash and brings them back at power-up.
// The record format is in cvspeak/settings_store.h.

#include <cstdint>

#include "cvspeak/bank.h"
#include "cvspeak/calibration.h"
#include "cvspeak/ui.h"

namespace storage {

// Before core 1 starts: loads the saved settings into `ui`, if there are any,
// and erases used-up sectors, so saves later on don't have to.
void begin(cvspeak::Ui& ui);

// The CV calibration. Save only before core 1 starts. False = nothing saved
// yet, or the write failed.
bool loadCalibration(cvspeak::Calibration& c);
bool saveCalibration(const cvspeak::Calibration& c);

// Core 0, every ms. Saves once the settings have been left alone for a few
// seconds, in a gap between words where possible.
void tick(const cvspeak::Ui& ui, bool speaking);

// For the serial report.
const char* status();

}  // namespace storage
