#pragma once
// The module's saved settings: a small log in flash, just below the word banks.
//
// Each save writes one 256-byte record into the next blank slot, so most
// saves need no erase (an erase stops the flash, and the audio, for ~50 ms).
// The newest good record wins. A record cut short by a power failure fails
// its CRC and the one before it is used.
//
// This file has no hardware calls: the firmware does the erasing and
// writing (firmware/src/storage.cpp), and the tests use an array.
//
// Record, 256 bytes, little-endian:
//     0  char[4]  magic "CVSS"
//     4  u16      version (1)
//     6  u16      reserved, 0
//     8  u32      sequence number, one more than the record before
//    12  u32      bank index
//    16  u32      word index
//    20  u32      phrase index
//    24  u32      CRC-32 of the phrase's text
//    28  u8       mode
//    29  u8       Turing loop length
//    30  u8       chirp, percent
//    31  u8       change, percent
//    32  char[16] bank name
//    48  char[32] word name
//    80  u8       tune, cents + 50 (0xFF in records from before it existed: 0 cents)
//    81  u8       TRIG while speaking: 0 = cut, 1 = skip (0xFF in older records: cut)
//    82           0xFF up to:
//   252  u32      CRC-32 of bytes [0, 252)

#include <cstddef>
#include <cstdint>

#include "cvspeak/bank.h"
#include "cvspeak/ui.h"

namespace cvspeak {

namespace store {
constexpr uint32_t kRecordSize = 256;   // one flash page
constexpr uint32_t kSectorSize = 4096;  // the smallest erase
constexpr uint32_t kSectors = 4;
constexpr uint32_t kRegionSize = kSectors * kSectorSize;
// Ends where the banks begin. Firmware and bank UF2s don't touch it.
constexpr uint32_t kFlashOffset = bank::kFlashOffset - kRegionSize;
}  // namespace store

// The newest good record in the region, or nullptr.
const uint8_t* findSettings(const uint8_t* region);

// Where the next record goes. If `erase` is set, its sector (the one starting
// at `offset`) must be erased first; that is never the newest record's sector.
struct StoreSlot {
    uint32_t offset = 0;  // from the start of the region
    bool erase = false;
};
StoreSlot nextSlot(const uint8_t* region);

// True if the sector can be erased now to save doing it later: it isn't blank
// and doesn't hold the newest record.
bool sectorIsStale(const uint8_t* region, uint32_t sector);

// Fills in the record to write after the newest one in `region`.
void encodeSettings(const Settings& s, const BankLibrary& library, const uint8_t* region,
                    uint8_t (&record)[store::kRecordSize]);

// Settings from a record. The bank, word and phrase are matched by name, so
// they survive loading different banks; anything that has gone goes back to
// the first one. Call Ui::clampSettings() after.
Settings decodeSettings(const uint8_t* record, const BankLibrary& library);

bool sameSettings(const Settings& a, const Settings& b);

}  // namespace cvspeak
