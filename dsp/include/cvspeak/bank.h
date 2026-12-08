#pragma once
// Word banks: the vocabulary and phrases the module speaks.
//
// A Bank is either the built-in vocabulary (compiled into the program from
// tools/words.txt and tools/phrases.txt) or a bank image: one binary blob,
// made by `bank_tool` or the web vocabulary tool, that the firmware reads
// straight out of QSPI flash and VCV loads from a .cvbank file. The image is
// read in place (no copying, no heap), so 30,000 words cost no RAM.
//
// Bank image format, version 1. All integers little-endian; offsets are
// from the start of the image.
//
//   Header, 32 bytes
//     0  char[4]  magic "CVSB"
//     4  u16      version (1)
//     6  u16      header size (32)
//     8  u32      total image size in bytes
//    12  u32      CRC-32 (IEEE, as zlib) of bytes [16, total size)
//    16  u16      word count (>= 1)
//    18  u16      phrase count (may be 0)
//    20  u32      word table offset
//    24  u32      phrase table offset
//    28  u32      reserved, 0
//
//   Word table: word count entries of 16 bytes
//     0  u32      name offset (NUL-terminated ASCII, upper case, <= 31 chars)
//     4  u32      LPC data offset (lpc_format.h bitstream, ends with a stop frame)
//     8  u16      LPC data bytes
//    10  u16      frames
//    12  f32      median voiced pitch period, in 8 kHz samples
//
//   Phrase table: phrase count entries of 12 bytes
//     0  u32      text offset (NUL-terminated ASCII)
//     4  u32      word list offset (u16 word indices, 2-byte aligned)
//     8  u16      word count (>= 1)
//    10  u16      reserved, 0
//
//   Strings, LPC data and word lists follow, in any order.
//
// The format grows by adding fields after these (a larger header size or a
// new version); readers reject versions they don't know.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cvspeak/word_bank.h"

namespace cvspeak {

namespace bank {
constexpr char kMagic[4] = {'C', 'V', 'S', 'B'};
constexpr uint16_t kVersion = 1;
constexpr uint32_t kHeaderSize = 32;
constexpr uint32_t kWordEntrySize = 16;
constexpr uint32_t kPhraseEntrySize = 12;
constexpr int kMaxNameLength = 31;
constexpr int kMaxWords = 65535;

// Where the hardware keeps a bank: QSPI flash from 1 MB to the end of the
// Pico 2's 4 MB. The firmware (about 120 KB) stays below 1 MB, so firmware
// updates and bank updates never overwrite each other. A bank UF2 targets
// kXipAddress; the firmware reads the bank in place through XIP.
constexpr uint32_t kFlashOffset = 0x00100000;
constexpr uint32_t kFlashRegionSize = 0x00300000;
constexpr uint32_t kXipAddress = 0x10000000 + kFlashOffset;
}  // namespace bank

enum class BankStatus : uint8_t {
    Ok,
    TooSmall,     // shorter than a header, or than the size it claims
    BadMagic,     // not a bank image (e.g. erased flash)
    BadVersion,   // made by a newer tool
    BadCrc,       // damaged or partly written
    BadLayout,    // header counts / table offsets out of range
    BadWord,      // a word entry points outside the image or isn't terminated
    BadPhrase,    // a phrase entry is out of range or names a missing word
};
const char* bankStatusName(BankStatus s);

class Bank {
public:
    // An empty bank (no words, no phrases).
    Bank() = default;

    // The vocabulary compiled into the program.
    static const Bank& builtin();

    // Wraps arrays in memory (tests, and the built-in bank). Not copied.
    static Bank fromArrays(const LpcWord* words, int numWords, const Phrase* phrases, int numPhrases);

    // Checks a bank image completely (CRC, every offset, every word index)
    // and, if it is good, points `out` at it. The image isn't copied and must
    // stay valid and unchanged while `out` is in use. `size` may be larger
    // than the image (e.g. a whole flash region). On failure `out` is unchanged.
    static BankStatus open(const uint8_t* image, size_t size, Bank& out);

    int numWords() const { return numWords_; }
    int numPhrases() const { return numPhrases_; }
    bool empty() const { return numWords_ == 0; }
    bool isImage() const { return image_ != nullptr; }
    size_t imageSize() const { return imageSize_; }

    // `index` must be in range.
    LpcWord word(int index) const;
    Phrase phrase(int index) const;
    const char* wordName(int index) const;

    // Index of the word or phrase with exactly this name, or -1.
    int findWord(const char* name) const;
    int findPhrase(const char* text) const;

private:
    const LpcWord* words_ = nullptr;
    const Phrase* phrases_ = nullptr;
    const uint8_t* image_ = nullptr;
    size_t imageSize_ = 0;
    uint32_t wordTable_ = 0;
    uint32_t phraseTable_ = 0;
    int numWords_ = 0;
    int numPhrases_ = 0;
};

// CRC-32 (IEEE 802.3, reflected, as zlib's crc32()). Pass the previous
// result as `crc` to continue a running CRC; start with 0.
uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0);

// Writes `source` as a bank image (desktop, VCV and the web tool; it
// allocates). Build a source from your own arrays with Bank::fromArrays.
// Returns an empty vector if the source breaks the format's limits (no
// words, over 65535 words or phrases, a name too long, a bad word index).
std::vector<uint8_t> writeBank(const Bank& source);

}  // namespace cvspeak
