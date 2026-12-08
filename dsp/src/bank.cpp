#include "cvspeak/bank.h"

#include <cmath>
#include <cstring>

namespace cvspeak {

namespace {

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
float rdf32(const uint8_t* p) {
    const uint32_t u = rd32(p);
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

void wr16(std::vector<uint8_t>& v, size_t at, uint16_t x) {
    v[at] = static_cast<uint8_t>(x);
    v[at + 1] = static_cast<uint8_t>(x >> 8);
}
void wr32(std::vector<uint8_t>& v, size_t at, uint32_t x) {
    for (int i = 0; i < 4; ++i) v[at + i] = static_cast<uint8_t>(x >> (8 * i));
}

// Phrase word lists are read in place as uint16_t, which needs a
// little-endian CPU (Arm, x86, WASM all are).
bool littleEndian() {
    const uint16_t one = 1;
    uint8_t b;
    std::memcpy(&b, &one, 1);
    return b == 1;
}

// True if a NUL-terminated string of at most maxLen chars starts at `off`.
bool stringAt(const uint8_t* image, uint32_t size, uint32_t off, int maxLen) {
    if (off >= size) return false;
    const uint32_t end = size - off;
    const uint32_t limit = maxLen >= 0 && static_cast<uint32_t>(maxLen) + 1 < end ? static_cast<uint32_t>(maxLen) + 1 : end;
    return std::memchr(image + off, 0, limit) != nullptr;
}

// Offset + length inside the image, without overflow.
bool inside(uint32_t off, uint32_t len, uint32_t size) { return off <= size && len <= size - off; }

}  // namespace

const char* bankStatusName(BankStatus s) {
    switch (s) {
        case BankStatus::Ok: return "ok";
        case BankStatus::TooSmall: return "too small";
        case BankStatus::BadMagic: return "not a bank";
        case BankStatus::BadVersion: return "newer version";
        case BankStatus::BadCrc: return "bad CRC";
        case BankStatus::BadLayout: return "bad layout";
        case BankStatus::BadWord: return "bad word";
        case BankStatus::BadPhrase: return "bad phrase";
    }
    return "?";
}

namespace {
// Table-driven: the module checks up to 3 MB of banks at power-up.
struct CrcTable {
    uint32_t t[256];
    constexpr CrcTable() : t() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            t[i] = c;
        }
    }
};
constexpr CrcTable kCrc;
}  // namespace

uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc) {
    crc = ~crc;
    for (size_t i = 0; i < size; ++i) crc = kCrc.t[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

const Bank& Bank::builtin() {
    static const Bank b = [] {
        Bank x = fromArrays(kWords, kNumWords, kPhrases, kNumPhrases);
        x.name_ = "BUILT-IN";
        return x;
    }();
    return b;
}

Bank Bank::fromArrays(const LpcWord* words, int numWords, const Phrase* phrases, int numPhrases) {
    Bank b;
    b.words_ = words;
    b.phrases_ = phrases;
    b.numWords_ = words ? numWords : 0;
    b.numPhrases_ = phrases ? numPhrases : 0;
    return b;
}

BankStatus Bank::open(const uint8_t* image, size_t available, Bank& out) {
    using namespace bank;
    if (!image || available < kHeaderSize) return BankStatus::TooSmall;
    if (std::memcmp(image, kMagic, 4) != 0) return BankStatus::BadMagic;
    if (rd16(image + 4) != kVersion) return BankStatus::BadVersion;
    const uint32_t headerSize = rd16(image + 6);
    const uint32_t size = rd32(image + 8);
    if (headerSize < kHeaderSize || size < headerSize) return BankStatus::BadLayout;
    if (size > available) return BankStatus::TooSmall;
    if (crc32(image + 16, size - 16) != rd32(image + 12)) return BankStatus::BadCrc;
    if (!littleEndian()) return BankStatus::BadLayout;

    const int numWords = rd16(image + 16);
    const int numPhrases = rd16(image + 18);
    const uint32_t wordTable = rd32(image + 20);
    const uint32_t phraseTable = rd32(image + 24);
    const uint32_t nameOff = rd32(image + 28);
    if (numWords < 1) return BankStatus::BadLayout;
    if (nameOff != 0 && !stringAt(image, size, nameOff, bank::kMaxBankName)) return BankStatus::BadLayout;
    if (!inside(wordTable, numWords * kWordEntrySize, size)) return BankStatus::BadLayout;
    if (!inside(phraseTable, numPhrases * kPhraseEntrySize, size)) return BankStatus::BadLayout;

    for (int i = 0; i < numWords; ++i) {
        const uint8_t* e = image + wordTable + i * kWordEntrySize;
        const uint32_t name = rd32(e), data = rd32(e + 4), bytes = rd16(e + 8);
        const float period = rdf32(e + 12);
        if (!stringAt(image, size, name, kMaxNameLength)) return BankStatus::BadWord;
        if (bytes == 0 || !inside(data, bytes, size)) return BankStatus::BadWord;
        if (!std::isfinite(period) || period < 0.f) return BankStatus::BadWord;
    }
    for (int i = 0; i < numPhrases; ++i) {
        const uint8_t* e = image + phraseTable + i * kPhraseEntrySize;
        const uint32_t text = rd32(e), list = rd32(e + 4), length = rd16(e + 8);
        if (!stringAt(image, size, text, -1)) return BankStatus::BadPhrase;
        if (length == 0 || list % 2 != 0 || !inside(list, length * 2, size)) return BankStatus::BadPhrase;
        if (reinterpret_cast<uintptr_t>(image + list) % 2 != 0) return BankStatus::BadPhrase;
        for (uint32_t w = 0; w < length; ++w)
            if (rd16(image + list + 2 * w) >= numWords) return BankStatus::BadPhrase;
    }

    Bank b;
    b.image_ = image;
    b.name_ = nameOff ? reinterpret_cast<const char*>(image + nameOff) : nullptr;
    b.imageSize_ = size;
    b.wordTable_ = wordTable;
    b.phraseTable_ = phraseTable;
    b.numWords_ = numWords;
    b.numPhrases_ = numPhrases;
    out = b;
    return BankStatus::Ok;
}

LpcWord Bank::word(int index) const {
    if (!image_) return words_[index];
    const uint8_t* e = image_ + wordTable_ + index * bank::kWordEntrySize;
    LpcWord w;
    w.name = reinterpret_cast<const char*>(image_ + rd32(e));
    w.data = image_ + rd32(e + 4);
    w.bytes = rd16(e + 8);
    w.frames = rd16(e + 10);
    w.medianPeriod = rdf32(e + 12);
    return w;
}

const char* Bank::wordName(int index) const {
    if (!image_) return words_[index].name;
    return reinterpret_cast<const char*>(image_ + rd32(image_ + wordTable_ + index * bank::kWordEntrySize));
}

Phrase Bank::phrase(int index) const {
    if (!image_) return phrases_[index];
    const uint8_t* e = image_ + phraseTable_ + index * bank::kPhraseEntrySize;
    Phrase p;
    p.text = reinterpret_cast<const char*>(image_ + rd32(e));
    p.words = reinterpret_cast<const uint16_t*>(image_ + rd32(e + 4));
    p.length = rd16(e + 8);
    return p;
}

int Bank::findWord(const char* name) const {
    if (!name) return -1;
    for (int i = 0; i < numWords_; ++i)
        if (std::strcmp(wordName(i), name) == 0) return i;
    return -1;
}

int Bank::findPhrase(const char* text) const {
    if (!text) return -1;
    for (int i = 0; i < numPhrases_; ++i)
        if (std::strcmp(phrase(i).text, text) == 0) return i;
    return -1;
}

std::vector<uint8_t> writeBank(const Bank& src, const char* name) {
    using namespace bank;
    const int nw = src.numWords(), np = src.numPhrases();
    if (nw < 1 || nw > kMaxWords || np > kMaxWords) return {};
    const size_t nameLen = name ? std::strlen(name) : 0;
    if (nameLen > static_cast<size_t>(kMaxBankName)) return {};

    // Layout: header, word table, phrase table, then for each word its name
    // and data, then for each phrase its word list (aligned) and text.
    const uint32_t wordTable = kHeaderSize;
    const uint32_t phraseTable = wordTable + nw * kWordEntrySize;
    std::vector<uint8_t> v(phraseTable + np * kPhraseEntrySize, 0);
    auto append = [&v](const void* p, size_t n) {
        const size_t at = v.size();
        v.resize(at + n);
        if (n) std::memcpy(v.data() + at, p, n);
        return static_cast<uint32_t>(at);
    };

    for (int i = 0; i < nw; ++i) {
        const LpcWord w = src.word(i);
        const size_t len = w.name ? std::strlen(w.name) : 0;
        if (len < 1 || len > static_cast<size_t>(kMaxNameLength) || !w.data || w.bytes == 0) return {};
        const uint32_t nameOff = append(w.name, len + 1);
        const uint32_t dataOff = append(w.data, w.bytes);
        const size_t e = wordTable + i * kWordEntrySize;
        wr32(v, e, nameOff);
        wr32(v, e + 4, dataOff);
        wr16(v, e + 8, w.bytes);
        wr16(v, e + 10, w.frames);
        uint32_t period;
        std::memcpy(&period, &w.medianPeriod, 4);
        wr32(v, e + 12, period);
    }
    for (int i = 0; i < np; ++i) {
        const Phrase p = src.phrase(i);
        if (!p.text || !p.words || p.length == 0) return {};
        if (v.size() % 2) v.push_back(0);
        const uint32_t listOff = static_cast<uint32_t>(v.size());
        for (int k = 0; k < p.length; ++k) {
            if (p.words[k] >= nw) return {};
            v.push_back(static_cast<uint8_t>(p.words[k]));
            v.push_back(static_cast<uint8_t>(p.words[k] >> 8));
        }
        const uint32_t textOff = append(p.text, std::strlen(p.text) + 1);
        const size_t e = phraseTable + i * kPhraseEntrySize;
        wr32(v, e, textOff);
        wr32(v, e + 4, listOff);
        wr16(v, e + 8, p.length);
    }
    const uint32_t nameOff = nameLen ? append(name, nameLen + 1) : 0;
    while (v.size() % 4) v.push_back(0);

    std::memcpy(v.data(), kMagic, 4);
    wr32(v, 28, nameOff);
    wr16(v, 4, kVersion);
    wr16(v, 6, kHeaderSize);
    wr32(v, 8, static_cast<uint32_t>(v.size()));
    wr16(v, 16, static_cast<uint16_t>(nw));
    wr16(v, 18, static_cast<uint16_t>(np));
    wr32(v, 20, wordTable);
    wr32(v, 24, phraseTable);
    wr32(v, 12, crc32(v.data() + 16, v.size() - 16));
    return v;
}

// ---- Libraries ---------------------------------------------------------------

bool BankLibrary::add(const Bank& b) {
    if (count_ >= bank::kMaxBanks + 1) return false;
    banks_[count_++] = b;
    return true;
}

int BankLibrary::find(const char* name) const {
    if (!name) return -1;
    for (int i = 0; i < count_; ++i)
        if (std::strcmp(banks_[i].name(), name) == 0) return i;
    return -1;
}

BankStatus BankLibrary::addImage(const uint8_t* image, size_t available, int* skipped) {
    using namespace bank;
    if (skipped) *skipped = 0;
    if (!image || available < kLibraryHeaderSize) return BankStatus::TooSmall;
    if (std::memcmp(image, kMagic, 4) == 0) {  // a plain bank
        Bank b;
        const BankStatus st = Bank::open(image, available, b);
        if (st == BankStatus::Ok) add(b);
        return st;
    }
    if (std::memcmp(image, kLibraryMagic, 4) != 0) return BankStatus::BadMagic;
    if (rd16(image + 4) != kVersion) return BankStatus::BadVersion;
    const int count = rd16(image + 6);
    const uint32_t size = rd32(image + 8);
    if (count < 1 || count > kMaxBanks) return BankStatus::BadLayout;
    const uint32_t tableEnd = kLibraryHeaderSize + 8u * static_cast<uint32_t>(count);
    if (size < tableEnd) return BankStatus::BadLayout;
    if (size > available) return BankStatus::TooSmall;
    if (crc32(image + kLibraryHeaderSize, tableEnd - kLibraryHeaderSize) != rd32(image + 12)) return BankStatus::BadCrc;
    int added = 0, bad = 0;
    for (int i = 0; i < count; ++i) {
        const uint32_t off = rd32(image + kLibraryHeaderSize + 8 * i);
        const uint32_t len = rd32(image + kLibraryHeaderSize + 8 * i + 4);
        Bank b;
        if (off % 4 == 0 && off >= tableEnd && inside(off, len, size) &&
            Bank::open(image + off, len, b) == BankStatus::Ok && add(b)) {
            ++added;
        } else {
            ++bad;
        }
    }
    if (skipped) *skipped = bad;
    return added ? BankStatus::Ok : BankStatus::BadWord;
}

std::vector<uint8_t> writeLibrary(const std::vector<std::vector<uint8_t>>& banks) {
    using namespace bank;
    if (banks.empty() || banks.size() > static_cast<size_t>(kMaxBanks)) return {};
    const uint32_t tableEnd = kLibraryHeaderSize + 8u * static_cast<uint32_t>(banks.size());
    std::vector<uint8_t> v(tableEnd, 0);
    for (size_t i = 0; i < banks.size(); ++i) {
        Bank check;
        if (Bank::open(banks[i].data(), banks[i].size(), check) != BankStatus::Ok) return {};
        while (v.size() % 4) v.push_back(0);
        wr32(v, kLibraryHeaderSize + 8 * i, static_cast<uint32_t>(v.size()));
        wr32(v, kLibraryHeaderSize + 8 * i + 4, static_cast<uint32_t>(check.imageSize()));
        v.insert(v.end(), banks[i].begin(), banks[i].begin() + static_cast<long>(check.imageSize()));
    }
    while (v.size() % 4) v.push_back(0);
    std::memcpy(v.data(), kLibraryMagic, 4);
    wr16(v, 4, kVersion);
    wr16(v, 6, static_cast<uint16_t>(banks.size()));
    wr32(v, 8, static_cast<uint32_t>(v.size()));
    wr32(v, 12, crc32(v.data() + kLibraryHeaderSize, tableEnd - kLibraryHeaderSize));
    return v;
}

}  // namespace cvspeak
