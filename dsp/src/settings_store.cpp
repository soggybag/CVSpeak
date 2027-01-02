#include "cvspeak/settings_store.h"

#include <cstring>

namespace cvspeak {

using namespace store;

namespace {

constexpr char kMagic[4] = {'C', 'V', 'S', 'S'};
constexpr uint16_t kVersion = 1;
constexpr uint32_t kCrcAt = kRecordSize - 4;

uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void wr32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

bool isBlank(const uint8_t* p, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i)
        if (p[i] != 0xFF) return false;
    return true;
}

bool isGood(const uint8_t* r) {
    return std::memcmp(r, kMagic, 4) == 0 && r[4] == kVersion && r[5] == 0 && crc32(r, kCrcAt) == rd32(r + kCrcAt);
}

uint32_t textCrc(const char* s) { return crc32(reinterpret_cast<const uint8_t*>(s), std::strlen(s)); }

uint8_t toPercent(float v) { return static_cast<uint8_t>(v * 100.f + 0.5f); }

// Copies a name into a zero-padded field, always terminated.
void putName(uint8_t* field, size_t size, const char* name) {
    std::memset(field, 0, size);
    const size_t n = std::strlen(name);
    std::memcpy(field, name, n < size ? n : size - 1);
}

}  // namespace

const uint8_t* findSettings(const uint8_t* region) {
    const uint8_t* best = nullptr;
    for (uint32_t at = 0; at < kRegionSize; at += kRecordSize) {
        const uint8_t* r = region + at;
        if (!isGood(r)) continue;
        // Signed difference, so the order survives the counter wrapping.
        if (!best || static_cast<int32_t>(rd32(r + 8) - rd32(best + 8)) > 0) best = r;
    }
    return best;
}

StoreSlot nextSlot(const uint8_t* region) {
    const uint8_t* newest = findSettings(region);
    uint32_t sector = 0;
    if (newest) {
        const uint32_t at = static_cast<uint32_t>(newest - region);
        sector = at / kSectorSize;
        // The next blank slot, past any damaged by a power cut.
        for (uint32_t o = at + kRecordSize; o < (sector + 1) * kSectorSize; o += kRecordSize)
            if (isBlank(region + o, kRecordSize)) return {o, false};
        sector = (sector + 1) % kSectors;
    }
    const uint32_t start = sector * kSectorSize;
    return {start, !isBlank(region + start, kSectorSize)};
}

bool sectorIsStale(const uint8_t* region, uint32_t sector) {
    const uint8_t* newest = findSettings(region);
    if (newest && static_cast<uint32_t>(newest - region) / kSectorSize == sector) return false;
    return !isBlank(region + sector * kSectorSize, kSectorSize);
}

void encodeSettings(const Settings& s, const BankLibrary& library, const uint8_t* region,
                    uint8_t (&r)[kRecordSize]) {
    const Bank& b = library[s.bank];
    const uint8_t* newest = findSettings(region);
    std::memset(r, 0xFF, kRecordSize);
    std::memcpy(r, kMagic, 4);
    wr32(r + 4, kVersion);  // and the reserved half
    wr32(r + 8, newest ? rd32(newest + 8) + 1 : 1);
    wr32(r + 12, static_cast<uint32_t>(s.bank));
    wr32(r + 16, static_cast<uint32_t>(s.word));
    wr32(r + 20, static_cast<uint32_t>(s.phrase));
    wr32(r + 24, s.phrase < b.numPhrases() ? textCrc(b.phrase(s.phrase).text) : 0);
    r[28] = static_cast<uint8_t>(s.mode);
    r[29] = static_cast<uint8_t>(s.length);
    r[30] = toPercent(s.chirp);
    r[31] = toPercent(s.change);
    putName(r + 32, 16, b.name());
    putName(r + 48, 32, s.word < b.numWords() ? b.wordName(s.word) : "");
    r[80] = static_cast<uint8_t>(s.tune + kMaxTune);
    r[81] = s.trigSkip ? 1 : 0;
    wr32(r + kCrcAt, crc32(r, kCrcAt));
}

Settings decodeSettings(const uint8_t* r, const BankLibrary& library) {
    Settings s;
    if (r[28] < kNumModes) s.mode = static_cast<Mode>(r[28]);
    s.length = r[29];
    s.chirp = static_cast<float>(r[30]) / 100.f;
    s.change = static_cast<float>(r[31]) / 100.f;
    s.tune = r[80] <= 2 * kMaxTune ? r[80] - kMaxTune : 0;
    s.trigSkip = r[81] == 1;

    const char* bankName = reinterpret_cast<const char*>(r + 32);
    const char* wordName = reinterpret_cast<const char*>(r + 48);
    // The saved position first: two banks (or phrases) can have the same name.
    const uint32_t bankAt = rd32(r + 12), wordAt = rd32(r + 16), phraseAt = rd32(r + 20), phraseCrc = rd32(r + 24);
    if (bankAt < static_cast<uint32_t>(library.count()) &&
        std::strcmp(library[static_cast<int>(bankAt)].name(), bankName) == 0) {
        s.bank = static_cast<int>(bankAt);
    } else {
        const int named = library.find(bankName);
        if (named < 0) return s;  // the bank has gone: start at the top of the first one
        s.bank = named;
    }

    const Bank& b = library[s.bank];
    if (wordAt < static_cast<uint32_t>(b.numWords()) && std::strcmp(b.wordName(static_cast<int>(wordAt)), wordName) == 0) {
        s.word = static_cast<int>(wordAt);
    } else {
        const int named = b.findWord(wordName);
        s.word = named < 0 ? 0 : named;
    }
    if (phraseAt < static_cast<uint32_t>(b.numPhrases()) && textCrc(b.phrase(static_cast<int>(phraseAt)).text) == phraseCrc) {
        s.phrase = static_cast<int>(phraseAt);
    } else {
        for (int i = 0; i < b.numPhrases(); ++i)
            if (textCrc(b.phrase(i).text) == phraseCrc) { s.phrase = i; break; }
    }
    return s;
}

bool sameSettings(const Settings& a, const Settings& b) {
    return a.bank == b.bank && a.mode == b.mode && a.word == b.word && a.phrase == b.phrase && a.length == b.length && a.tune == b.tune &&
           a.trigSkip == b.trigSkip &&
           toPercent(a.chirp) == toPercent(b.chirp) && toPercent(a.change) == toPercent(b.change);
}

}  // namespace cvspeak
