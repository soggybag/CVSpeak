#pragma once
// Wraps a bank or library as a UF2, for drag and drop onto the RP2350 drive
// (bank_tool and the web vocabulary tool). Allocates: not for the firmware.

#include <cstdint>
#include <cstring>
#include <vector>

namespace cvspeak {

// UF2: 512-byte blocks, 256 data bytes each. The ABSOLUTE family tells the
// RP2350 boot ROM to write each block at its own address without treating
// the download as a program image, so the firmware keeps booting.
inline constexpr uint32_t kUf2Magic0 = 0x0A324655, kUf2Magic1 = 0x9E5D5157, kUf2MagicEnd = 0x0AB16F30;
inline constexpr uint32_t kUf2FlagFamily = 0x00002000;
inline constexpr uint32_t kAbsoluteFamily = 0xe48bff57;

inline std::vector<uint8_t> makeUf2(const std::vector<uint8_t>& data, uint32_t address) {
    const uint32_t blocks = static_cast<uint32_t>((data.size() + 255) / 256);
    std::vector<uint8_t> out(blocks * 512, 0);
    auto put = [&out](size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) out[at + i] = static_cast<uint8_t>(v >> (8 * i));
    };
    for (uint32_t b = 0; b < blocks; ++b) {
        const size_t at = b * 512;
        put(at + 0, kUf2Magic0);
        put(at + 4, kUf2Magic1);
        put(at + 8, kUf2FlagFamily);
        put(at + 12, address + b * 256);
        put(at + 16, 256);
        put(at + 20, b);
        put(at + 24, blocks);
        put(at + 28, kAbsoluteFamily);
        const size_t n = data.size() - b * 256 < 256 ? data.size() - b * 256 : 256;
        std::memcpy(out.data() + at + 32, data.data() + b * 256, n);
        // Pad the last block with 0xFF (erased flash) rather than zeros.
        if (n < 256) std::memset(out.data() + at + 32 + n, 0xFF, 256 - n);
        put(at + 508, kUf2MagicEnd);
    }
    return out;
}

}  // namespace cvspeak
