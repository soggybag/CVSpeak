#pragma once
// Minimal WAV reader (most formats) and 16-bit mono writer for desktop tools
// and tests (not part of dsp/).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace cvspeak::tools {

inline bool writeWav16(const char* path, const std::vector<float>& samples, int sampleRate) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;

    auto u32 = [f](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [f](uint16_t v) { std::fwrite(&v, 2, 1, f); };

    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
    std::fwrite("RIFF", 1, 4, f);
    u32(36 + dataBytes);
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);  // PCM
    u16(1);  // mono
    u32(static_cast<uint32_t>(sampleRate));
    u32(static_cast<uint32_t>(sampleRate * 2));
    u16(2);
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32(dataBytes);

    for (float s : samples) {
        if (s > 1.f) s = 1.f;
        if (s < -1.f) s = -1.f;
        const int16_t v = static_cast<int16_t>(s * 32767.f);
        std::fwrite(&v, 2, 1, f);
    }
    std::fclose(f);
    return true;
}

// Reads a WAV file: PCM 8/16/24/32-bit or float 32/64-bit, any channel
// count (mixed to mono), any rate. Chunks other than fmt/data are skipped
// (macOS `say` adds an FLLR padding chunk). Returns false and sets `error`
// on anything else.
inline bool readWav(const char* path, std::vector<float>& samples, int& sampleRate, const char** error = nullptr) {
    const char* dummy;
    const char*& err = error ? *error : dummy;
    err = "can't open";
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char riff[12];
    if (std::fread(riff, 1, 12, f) != 12 || std::memcmp(riff, "RIFF", 4) != 0 ||
        std::memcmp(riff + 8, "WAVE", 4) != 0) {
        std::fclose(f);
        err = "not a WAV file";
        return false;
    }
    bool haveFmt = false, ok = false;
    uint16_t format = 0, channels = 0, bits = 0;
    char id[4];
    uint32_t size;
    err = "no audio data";
    while (std::fread(id, 1, 4, f) == 4 && std::fread(&size, 4, 1, f) == 1) {
        if (std::memcmp(id, "fmt ", 4) == 0) {
            uint8_t fmt[40] = {};
            const uint32_t n = size < 40 ? size : 40;
            if (size < 16 || std::fread(fmt, 1, n, f) != n) break;
            uint32_t rate;
            std::memcpy(&format, fmt, 2);
            std::memcpy(&channels, fmt + 2, 2);
            std::memcpy(&rate, fmt + 4, 4);
            std::memcpy(&bits, fmt + 14, 2);
            if (format == 0xFFFE && size >= 26) std::memcpy(&format, fmt + 24, 2);  // WAVE_FORMAT_EXTENSIBLE
            const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
            const bool flt = format == 3 && (bits == 32 || bits == 64);
            if (!(pcm || flt) || channels == 0) {
                err = "unsupported WAV encoding (want PCM or float)";
                break;
            }
            sampleRate = static_cast<int>(rate);
            haveFmt = true;
            std::fseek(f, static_cast<long>(size - n + (size & 1)), SEEK_CUR);
        } else if (std::memcmp(id, "data", 4) == 0 && haveFmt) {
            const int bytesPer = bits / 8;
            std::vector<uint8_t> raw(size);
            const size_t got = std::fread(raw.data(), 1, size, f);
            const size_t frames = got / (bytesPer * channels);
            samples.assign(frames, 0.f);
            for (size_t i = 0; i < frames; ++i) {
                float sum = 0.f;
                for (int c = 0; c < channels; ++c) {
                    const uint8_t* p = raw.data() + (i * channels + c) * bytesPer;
                    float v = 0.f;
                    if (format == 3 && bits == 32) {
                        std::memcpy(&v, p, 4);
                    } else if (format == 3) {
                        double d;
                        std::memcpy(&d, p, 8);
                        v = static_cast<float>(d);
                    } else if (bits == 8) {
                        v = (static_cast<float>(p[0]) - 128.f) / 128.f;
                    } else if (bits == 16) {
                        v = static_cast<float>(static_cast<int16_t>(p[0] | (p[1] << 8))) / 32768.f;
                    } else if (bits == 24) {
                        const int32_t x = static_cast<int32_t>((p[0] << 8) | (p[1] << 16) | (static_cast<uint32_t>(p[2]) << 24)) >> 8;
                        v = static_cast<float>(x) / 8388608.f;
                    } else {
                        int32_t x;
                        std::memcpy(&x, p, 4);
                        v = static_cast<float>(x) / 2147483648.f;
                    }
                    sum += v;
                }
                samples[i] = sum / static_cast<float>(channels);
            }
            ok = frames > 0;
            if (!ok) err = "empty";
            break;
        } else {
            std::fseek(f, static_cast<long>(size + (size & 1)), SEEK_CUR);
        }
    }
    std::fclose(f);
    if (ok) err = nullptr;
    return ok;
}

// Old name: any format readWav accepts.
inline bool readWav16(const char* path, std::vector<float>& samples, int& sampleRate) {
    return readWav(path, samples, sampleRate);
}

}  // namespace cvspeak::tools
