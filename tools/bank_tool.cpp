// Bank image tool (desktop). See dsp/include/cvspeak/bank.h for the format.
//
//   bank_tool build OUT.cvbank          write the built-in vocabulary as a bank image
//   bank_tool info  FILE.cvbank         check an image and list its words and phrases
//   bank_tool uf2   IN.cvbank OUT.uf2   wrap an image for drag-and-drop onto the Pico 2
//
// To install a bank on the module: hold BOOTSEL, plug in USB, drag the .uf2
// onto the RP2350 drive. Only the bank region (flash 1 MB and up) is written;
// the firmware is untouched, and a firmware update leaves the bank alone.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "cvspeak/bank.h"

using namespace cvspeak;

namespace {

bool readFile(const char* path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    std::fclose(f);
    return true;
}

bool writeFile(const char* path, const std::vector<uint8_t>& data) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    return std::fclose(f) == 0 && ok;
}

// UF2: 512-byte blocks, 256 data bytes each. The ABSOLUTE family tells the
// RP2350 boot ROM to write each block at its own address without treating
// the download as a program image, so the firmware keeps booting.
constexpr uint32_t kUf2Magic0 = 0x0A324655, kUf2Magic1 = 0x9E5D5157, kUf2MagicEnd = 0x0AB16F30;
constexpr uint32_t kUf2FlagFamily = 0x00002000;
constexpr uint32_t kAbsoluteFamily = 0xe48bff57;

std::vector<uint8_t> makeUf2(const std::vector<uint8_t>& data, uint32_t address) {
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

int usage() {
    std::fprintf(stderr,
                 "usage: bank_tool build OUT.cvbank\n"
                 "       bank_tool info FILE.cvbank\n"
                 "       bank_tool uf2 IN.cvbank OUT.uf2\n");
    return 2;
}

int openOrComplain(const char* path, std::vector<uint8_t>& data, Bank& bank) {
    if (!readFile(path, data)) {
        std::fprintf(stderr, "can't read %s\n", path);
        return 1;
    }
    const BankStatus st = Bank::open(data.data(), data.size(), bank);
    if (st != BankStatus::Ok) {
        std::fprintf(stderr, "%s: %s\n", path, bankStatusName(st));
        return 1;
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string cmd = argv[1];

    if (cmd == "build" && argc == 3) {
        const std::vector<uint8_t> img = writeBank(Bank::builtin());
        if (img.empty() || !writeFile(argv[2], img)) {
            std::fprintf(stderr, "can't write %s\n", argv[2]);
            return 1;
        }
        std::printf("%s: %d words, %d phrases, %zu bytes\n", argv[2], Bank::builtin().numWords(),
                    Bank::builtin().numPhrases(), img.size());
        return 0;
    }

    if (cmd == "info" && argc == 3) {
        std::vector<uint8_t> data;
        Bank b;
        if (int r = openOrComplain(argv[2], data, b)) return r;
        size_t lpcBytes = 0;
        for (int i = 0; i < b.numWords(); ++i) lpcBytes += b.word(i).bytes;
        std::printf("%s: ok, %d words, %d phrases, %zu bytes (%zu of LPC data, %.0f bytes/word)\n", argv[2],
                    b.numWords(), b.numPhrases(), b.imageSize(), lpcBytes,
                    static_cast<double>(b.imageSize()) / b.numWords());
        std::printf("flash use: %.1f%% of the %u KB bank region\n",
                    100.0 * static_cast<double>(b.imageSize()) / bank::kFlashRegionSize,
                    bank::kFlashRegionSize / 1024);
        std::printf("\nwords:\n");
        for (int i = 0; i < b.numWords(); ++i) {
            const LpcWord w = b.word(i);
            std::printf("  %4d  %-16s %3u frames %4u bytes\n", i, w.name, w.frames, w.bytes);
        }
        std::printf("\nphrases:\n");
        for (int i = 0; i < b.numPhrases(); ++i) std::printf("  %4d  %s\n", i, b.phrase(i).text);
        return 0;
    }

    if (cmd == "uf2" && argc == 4) {
        std::vector<uint8_t> data;
        Bank b;
        if (int r = openOrComplain(argv[2], data, b)) return r;
        if (b.imageSize() > bank::kFlashRegionSize) {
            std::fprintf(stderr, "%s: %zu bytes, larger than the %u byte bank region\n", argv[2], b.imageSize(),
                         bank::kFlashRegionSize);
            return 1;
        }
        data.resize(b.imageSize());
        const std::vector<uint8_t> uf2 = makeUf2(data, bank::kXipAddress);
        if (!writeFile(argv[3], uf2)) {
            std::fprintf(stderr, "can't write %s\n", argv[3]);
            return 1;
        }
        std::printf("%s: %zu blocks at 0x%08X\n", argv[3], uf2.size() / 512, bank::kXipAddress);
        return 0;
    }

    return usage();
}
