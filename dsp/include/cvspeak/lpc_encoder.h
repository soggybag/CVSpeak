#pragma once
// LPC encoder: turns a recording into the CVSpeak bitstream (lpc_format.h).
// Desktop tools, and later the web vocabulary tool (WASM). It allocates, so
// it is never called on the firmware or the audio thread.

#include <cstdint>
#include <vector>

namespace cvspeak {

struct EncodedWord {
    std::vector<uint8_t> bytes;  // bitstream, ends with a stop frame
    int frames = 0;              // frames between the trimmed silences
    int voicedFrames = 0;
    float medianPeriod = 0.f;    // median voiced pitch period, 8 kHz samples
    int minEnergy = 99, maxEnergy = 0;
};

// Encodes 8 kHz mono samples (any level: words are normalized to -1 dBFS).
// Leading and trailing silence is trimmed.
EncodedWord encodeWord(std::vector<float> samples);

// Resamples to the encoder's 8 kHz with a windowed-sinc low-pass at about
// 3.7 kHz, so recordings at any rate (44.1k, 48k, ...) can be encoded.
std::vector<float> resampleTo8k(const std::vector<float>& in, int sampleRate);

}  // namespace cvspeak
