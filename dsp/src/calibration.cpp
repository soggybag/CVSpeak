#include "cvspeak/calibration.h"

#include <cmath>
#include <cstring>

namespace cvspeak {

using namespace store;

namespace {

constexpr char kCalMagic[4] = {'C', 'V', 'C', 'A'};
constexpr uint8_t kCalVersion = 1;
constexpr uint32_t kCalCrcAt = kRecordSize - 4;

// 1% parts stay well inside these; a forgotten cable or a wrong voltage doesn't.
constexpr float kZeroTolerance = 0.06f;  // ADC volts
constexpr float kGainTolerance = 0.05f;  // of the design scale

const char* const kNames[kNumCvInputs] = {"V/OCT", "SEL", "SPEED", "FORM", "BEND"};

uint32_t get32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

float getFloat(const uint8_t* p) {
    const uint32_t v = get32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void putFloat(uint8_t* p, float f) {
    uint32_t v;
    std::memcpy(&v, &f, 4);
    put32(p, v);
}

bool calibrationIsGood(const uint8_t* r) {
    return std::memcmp(r, kCalMagic, 4) == 0 && r[4] == kCalVersion && crc32(r, kCalCrcAt) == get32(r + kCalCrcAt);
}

bool allErased(const uint8_t* p, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i)
        if (p[i] != 0xFF) return false;
    return true;
}

// "-1.23V", no printf.
void formatVolts(char (&out)[12], float v) {
    int n = 0;
    int c = static_cast<int>(std::lround(v * 100.f));
    c = c > 9999 ? 9999 : (c < -9999 ? -9999 : c);
    if (c < 0) {
        out[n++] = '-';
        c = -c;
    }
    if (c >= 1000) out[n++] = static_cast<char>('0' + c / 1000);
    out[n++] = static_cast<char>('0' + c / 100 % 10);
    out[n++] = '.';
    out[n++] = static_cast<char>('0' + c / 10 % 10);
    out[n++] = static_cast<char>('0' + c % 10);
    out[n++] = 'V';
    out[n] = 0;
}

void centred(Framebuffer& fb, int y, const char* s, int scale = 1) {
    fb.drawText((Framebuffer::kWidth - Framebuffer::textWidth(s, scale)) / 2, y, s, scale);
}

}  // namespace

bool findCalibration(const uint8_t* sector, Calibration& out) {
    for (uint32_t at = kSectorSize; at > 0; at -= kRecordSize) {
        const uint8_t* r = sector + at - kRecordSize;
        if (!calibrationIsGood(r)) continue;
        for (int i = 0; i < kNumCvInputs; ++i) {
            out.zero[i] = getFloat(r + 8 + 8 * i);
            out.gain[i] = getFloat(r + 12 + 8 * i);
        }
        return true;
    }
    return false;
}

void encodeCalibration(const Calibration& c, uint8_t (&r)[kRecordSize]) {
    std::memset(r, 0xFF, kRecordSize);
    std::memcpy(r, kCalMagic, 4);
    put32(r + 4, kCalVersion);
    for (int i = 0; i < kNumCvInputs; ++i) {
        putFloat(r + 8 + 8 * i, c.zero[i]);
        putFloat(r + 12 + 8 * i, c.gain[i]);
    }
    put32(r + kCalCrcAt, crc32(r, kCalCrcAt));
}

StoreSlot nextCalibrationSlot(const uint8_t* sector) {
    // After the last used slot, so that the last good record is the newest.
    uint32_t at = kSectorSize;
    while (at > 0 && allErased(sector + at - kRecordSize, kRecordSize)) at -= kRecordSize;
    if (at == kSectorSize) return {0, true};
    return {at, false};
}

void CalibrationWizard::setGain(int input, float adcVolts, Step next) {
    const float design = Calibration().gain[input];
    const float gain = (cal_.zero[input] - adcVolts) / static_cast<float>(reference_);
    if (!(std::fabs(gain - design) <= kGainTolerance * design)) {
        error_ = "WRONG VOLTAGE?";
        return;
    }
    cal_.gain[input] = gain;
    step_ = next;
}

void CalibrationWizard::push(const float (&adc)[kNumCvInputs]) {
    error_ = nullptr;
    errorInput_ = -1;
    switch (step_) {
        case Step::Zero: {
            const Calibration design;
            for (int i = 0; i < kNumCvInputs; ++i) {
                if (!(std::fabs(adc[i] - design.zero[i]) <= kZeroTolerance)) {
                    error_ = "NOT 0V: ";
                    errorInput_ = i;
                    return;
                }
            }
            for (int i = 0; i < kNumCvInputs; ++i) cal_.zero[i] = adc[i];
            step_ = Step::Voct;
            break;
        }
        case Step::Voct: setGain(kCvVoct, adc[kCvVoct], Step::Select); break;
        case Step::Select: setGain(kCvSelect, adc[kCvSelect], Step::Save); break;
        case Step::Done: finished_ = true; break;
        default: break;
    }
}

void CalibrationWizard::back() {
    error_ = nullptr;
    errorInput_ = -1;
    switch (step_) {
        case Step::Zero: step_ = Step::Cancelled; break;
        case Step::Voct: step_ = Step::Select; break;
        case Step::Select: step_ = Step::Save; break;
        case Step::Done: finished_ = true; break;
        default: break;
    }
}

void CalibrationWizard::turn(int detents) {
    if (detents == 0 || (step_ != Step::Voct && step_ != Step::Select)) return;
    error_ = nullptr;  // shows the reading again
    reference_ += detents;
    reference_ = reference_ < 1 ? 1 : (reference_ > 4 ? 4 : reference_);
}

void CalibrationWizard::saved(bool ok) {
    ok_ = ok;
    step_ = Step::Done;
}

void CalibrationWizard::render(Framebuffer& fb, const float (&adc)[kNumCvInputs]) const {
    fb.clear();
    const char* title = "CALIBRATE";
    if (step_ == Step::Zero) title = "CALIBRATE 1/3";
    if (step_ == Step::Voct) title = "CALIBRATE 2/3";
    if (step_ == Step::Select) title = "CALIBRATE 3/3";
    fb.drawText(0, 0, title);
    fb.hline(0, 9, Framebuffer::kWidth);

    if (step_ == Step::Zero) {
        centred(fb, 15, "UNPLUG ALL FIVE");
        centred(fb, 25, "CV INPUTS");
        if (error_) {
            char line[24];
            std::strcpy(line, error_);
            std::strcat(line, kNames[errorInput_]);
            centred(fb, 40, line);
        }
        fb.drawText(0, 56, "PUSH: OK");
        const char* b = "BACK: QUIT";
        fb.drawText(Framebuffer::kWidth - Framebuffer::textWidth(b), 56, b);
    } else if (step_ == Step::Voct || step_ == Step::Select) {
        const int input = step_ == Step::Voct ? kCvVoct : kCvSelect;
        char want[4] = {'+', static_cast<char>('0' + reference_), 'V', 0};
        centred(fb, 13, step_ == Step::Voct ? "INTO V/OCT (TURN):" : "INTO SEL (TURN):");
        centred(fb, 23, want, 2);
        if (error_) {
            centred(fb, 44, error_);
        } else {
            char volts[12], line[20] = "READS ";
            formatVolts(volts, cal_.volts(input, adc[input]));
            std::strcat(line, volts);
            centred(fb, 44, line);
        }
        fb.drawText(0, 56, "PUSH: OK");
        const char* b = "BACK: SKIP";
        fb.drawText(Framebuffer::kWidth - Framebuffer::textWidth(b), 56, b);
    } else if (step_ == Step::Done) {
        centred(fb, 24, ok_ ? "SAVED" : "FAILED", 2);
        centred(fb, 56, "PUSH: START");
    }
}

}  // namespace cvspeak
