#include "cvspeak/lpc_encoder.h"

#include <algorithm>
#include <cmath>

#include "cvspeak/lpc_analysis.h"
#include "cvspeak/lpc_format.h"

namespace cvspeak {

using namespace lpc;

namespace {

constexpr int kLpcWindow = 300;     // 37.5 ms Hamming window per frame
constexpr int kPitchWindow = 400;   // 50 ms, long enough for a 50 Hz period
constexpr float kVoicedMinDb = -42.f;
constexpr float kPeakTarget = 0.89f;  // normalize every word to -1 dBFS

// Copies `len` samples centered on `center` (zero outside the signal).
std::vector<float> segment(const std::vector<float>& s, int center, int len) {
    std::vector<float> out(len, 0.f);
    const int start = center - len / 2;
    for (int i = 0; i < len; ++i) {
        const int j = start + i;
        if (j >= 0 && j < static_cast<int>(s.size())) out[i] = s[j];
    }
    return out;
}

}  // namespace

EncodedWord encodeWord(std::vector<float> x) {
    float peak = 0.f;
    for (float v : x) peak = std::max(peak, std::fabs(v));
    if (peak > 0.f)
        for (float& v : x) v *= kPeakTarget / peak;

    std::vector<float> pre(x.size());
    for (size_t n = 0; n < x.size(); ++n) pre[n] = x[n] - kPreEmphasis * (n ? x[n - 1] : 0.f);

    // Two cascaded one-pole low-passes (~900 Hz) clean up pitch detection.
    std::vector<float> lp(x.size());
    const float a = std::exp(-6.2831853f * 900.f / static_cast<float>(kSampleRate));
    float z1 = 0.f, z2 = 0.f;
    for (size_t n = 0; n < x.size(); ++n) {
        z1 = x[n] + a * (z1 - x[n]);
        z2 = z1 + a * (z2 - z1);
        lp[n] = z2;
    }

    std::vector<float> hamming(kLpcWindow);
    for (int i = 0; i < kLpcWindow; ++i)
        hamming[i] = 0.54f - 0.46f * std::cos(6.2831853f * static_cast<float>(i) / (kLpcWindow - 1));

    const int numFrames = static_cast<int>((x.size() + kFrameSamples - 1) / kFrameSamples);
    struct Raw {
        float rms = 0.f;
        float k[kOrder] = {};
        float period = 0.f;
        float corr = 0.f;
        float zcr = 0.f;
        bool voiced = false;
    };
    std::vector<Raw> raw(numFrames);

    for (int m = 0; m < numFrames; ++m) {
        const int center = m * kFrameSamples + kFrameSamples / 2;

        std::vector<float> w = segment(pre, center, kLpcWindow);
        for (int i = 0; i < kLpcWindow; ++i) w[i] *= hamming[i];
        float r[kOrder + 1];
        autocorrelate(w.data(), kLpcWindow, r, kOrder);
        r[0] = r[0] * 1.0001f + 1e-9f;  // white-noise correction for conditioning
        levinson(r, kOrder, raw[m].k);

        float sum = 0.f;
        int count = 0, crossings = 0;
        for (int i = m * kFrameSamples; i < (m + 1) * kFrameSamples && i < static_cast<int>(pre.size()); ++i) {
            sum += pre[i] * pre[i];
            if (i > 0 && (x[i] >= 0.f) != (x[i - 1] >= 0.f)) ++crossings;
            ++count;
        }
        raw[m].rms = count ? std::sqrt(sum / static_cast<float>(count)) : 0.f;
        raw[m].zcr = count ? static_cast<float>(crossings) / static_cast<float>(count) : 0.f;

        std::vector<float> p = segment(lp, center, kPitchWindow);
        raw[m].period = detectPitch(p.data(), kPitchWindow, 16, 160, 0.f, &raw[m].corr);
    }

    int peakEnergy = 0;
    for (const Raw& r : raw) peakEnergy = std::max(peakEnergy, quantizeEnergy(r.rms));
    for (Raw& r : raw) {
        VoicingFeatures f;
        f.corr = r.corr;
        f.k1 = r.k[0];
        f.zcr = r.zcr;
        f.belowPeak = peakEnergy - quantizeEnergy(r.rms);
        const float db = r.rms > 0.f ? 20.f * std::log10(r.rms) : -200.f;
        r.voiced = classifyVoiced(f) && db > kVoicedMinDb && r.period > 0.f;
    }

    // Remove single-frame voicing flips, then median-3 the pitch track.
    for (int m = 1; m + 1 < numFrames; ++m) {
        if (raw[m - 1].voiced == raw[m + 1].voiced && raw[m].voiced != raw[m - 1].voiced) {
            raw[m].voiced = raw[m - 1].voiced;
            if (raw[m].voiced && raw[m].period <= 0.f)
                raw[m].period = 0.5f * (raw[m - 1].period + raw[m + 1].period);
        }
    }
    // Fix octave errors (creaky voice often correlates best at 2x the period):
    // pull each period to within ~0.7..1.4x of its voiced neighbours' median.
    for (int m = 0; m < numFrames; ++m) {
        if (!raw[m].voiced) continue;
        std::vector<float> near;
        for (int d = -2; d <= 2; ++d) {
            const int j = m + d;
            if (d != 0 && j >= 0 && j < numFrames && raw[j].voiced) near.push_back(raw[j].period);
        }
        if (near.empty()) continue;
        std::sort(near.begin(), near.end());
        const float ref = near[near.size() / 2];
        while (raw[m].period > 1.7f * ref && raw[m].period / 2.f >= 16.f) raw[m].period /= 2.f;
        while (raw[m].period < 0.6f * ref && raw[m].period * 2.f <= 160.f) raw[m].period *= 2.f;
    }

    std::vector<float> smoothed(numFrames, 0.f);
    for (int m = 0; m < numFrames; ++m) {
        if (!raw[m].voiced) continue;
        std::vector<float> win;
        for (int d = -1; d <= 1; ++d) {
            const int j = m + d;
            if (j >= 0 && j < numFrames && raw[j].voiced) win.push_back(raw[j].period);
        }
        std::sort(win.begin(), win.end());
        smoothed[m] = win[win.size() / 2];
    }

    std::vector<FrameCodes> codes(numFrames);
    for (int m = 0; m < numFrames; ++m) {
        FrameCodes& f = codes[m];
        f.energy = static_cast<uint8_t>(quantizeEnergy(raw[m].rms));
        f.pitch = raw[m].voiced ? static_cast<uint8_t>(quantizePitch(smoothed[m])) : 0;
        for (int i = 0; i < kOrder; ++i) f.k[i] = static_cast<uint8_t>(quantizeK(i, raw[m].k[i]));
    }

    // Trim leading and trailing silence so triggers speak immediately.
    int first = 0, last = numFrames - 1;
    while (first <= last && codes[first].energy == kEnergySilent) ++first;
    while (last >= first && codes[last].energy == kEnergySilent) --last;

    EncodedWord out;
    std::vector<uint8_t> buffer(16 * numFrames + 16);
    BitWriter writer(buffer.data(), static_cast<int>(buffer.size()));
    const FrameCodes* prevCoded = nullptr;
    std::vector<float> voicedPeriods;

    for (int m = first; m <= last; ++m) {
        FrameCodes f = codes[m];
        if (f.energy != kEnergySilent) {
            out.minEnergy = std::min<int>(out.minEnergy, f.energy);
            out.maxEnergy = std::max<int>(out.maxEnergy, f.energy);
            // Repeat when the filter barely changed: saves the K bits.
            if (prevCoded && (prevCoded->pitch != 0) == (f.pitch != 0)) {
                const int n = f.pitch ? kOrder : kUnvoicedOrder;
                int diff = 0;
                for (int i = 0; i < n; ++i) diff += std::abs(f.k[i] - prevCoded->k[i]);
                if (diff <= 1) {
                    f.repeat = true;
                    for (int i = 0; i < kOrder; ++i) f.k[i] = prevCoded->k[i];
                }
            }
            if (!f.repeat) prevCoded = &codes[m];
            if (f.pitch) {
                ++out.voicedFrames;
                voicedPeriods.push_back(pitchPeriod(f.pitch));
            }
        }
        writeFrame(writer, f);
        ++out.frames;
    }
    FrameCodes stop;
    stop.energy = kEnergyStop;
    writeFrame(writer, stop);
    out.bytes.assign(buffer.begin(), buffer.begin() + writer.bytes());

    if (voicedPeriods.empty()) {
        out.medianPeriod = 64.f;  // 125 Hz, only used for unvoiced-only words
    } else {
        std::sort(voicedPeriods.begin(), voicedPeriods.end());
        out.medianPeriod = voicedPeriods[voicedPeriods.size() / 2];
    }
    return out;
}


std::vector<float> resampleTo8k(const std::vector<float>& in, int sampleRate) {
    if (sampleRate == kSampleRate || sampleRate <= 0) return in;
    const float ratio = static_cast<float>(sampleRate) / static_cast<float>(kSampleRate);  // input samples per output
    // Cutoff relative to the input rate: 3.7 kHz, or lower if the input is
    // slower than 8 kHz (then it only interpolates).
    const float cutoff = std::min(3700.f, 0.46f * static_cast<float>(sampleRate)) / static_cast<float>(sampleRate);
    const int half = static_cast<int>(std::ceil(8.f / cutoff / 2.f));  // ~8 zero crossings each side
    const size_t outLen = static_cast<size_t>(static_cast<float>(in.size()) / ratio);
    std::vector<float> out(outLen);
    for (size_t n = 0; n < outLen; ++n) {
        const float t = static_cast<float>(n) * ratio;
        const int c = static_cast<int>(t);
        float sum = 0.f;
        for (int k = c - half + 1; k <= c + half; ++k) {
            if (k < 0 || k >= static_cast<int>(in.size())) continue;
            const float d = t - static_cast<float>(k);
            const float x = 2.f * cutoff * d;
            const float sinc = std::fabs(x) < 1e-6f ? 1.f : std::sin(3.14159265f * x) / (3.14159265f * x);
            const float w = 0.5f + 0.5f * std::cos(3.14159265f * d / static_cast<float>(half));  // Hann
            sum += in[k] * 2.f * cutoff * sinc * w;
        }
        out[n] = sum;
    }
    return out;
}

}  // namespace cvspeak
