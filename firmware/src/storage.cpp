#include "storage.h"

#include <cstring>

#include "cvspeak/calibration.h"
#include "cvspeak/settings_store.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "pico/flash.h"

namespace storage {

namespace {

using namespace cvspeak;

static_assert(store::kRecordSize == FLASH_PAGE_SIZE && store::kSectorSize == FLASH_SECTOR_SIZE);
static_assert(store::kFlashOffset % FLASH_SECTOR_SIZE == 0);

const uint8_t* const kRegion = reinterpret_cast<const uint8_t*>(XIP_BASE + store::kFlashOffset);

const uint8_t* const kCalibration = reinterpret_cast<const uint8_t*>(XIP_BASE + store::kCalibrationOffset);

constexpr uint32_t kQuietMs = 3000;       // unchanged this long before saving
constexpr uint32_t kPatienceMs = 30000;   // then save even while speaking (a 0.4 ms gap)
constexpr uint32_t kLockoutMs = 100;      // longest wait for core 1 to pause
constexpr int kMaxFailures = 3;

Settings saved, pending;
uint32_t waited = 0;
int failures = 0;
const char* state = "none yet";

struct Job {
    StoreSlot slot;
    uint8_t record[store::kRecordSize];
};
Job job;  // static: the flash code can't read it from flash

// Runs with core 1 paused and interrupts off.
void writeJob(void*) {
    if (job.slot.erase) flash_range_erase(store::kFlashOffset + job.slot.offset, FLASH_SECTOR_SIZE);
    flash_range_program(store::kFlashOffset + job.slot.offset, job.record, FLASH_PAGE_SIZE);
}

}  // namespace

void begin(Ui& ui) {
    if (const uint8_t* r = findSettings(kRegion)) {
        ui.settings() = decodeSettings(r, ui.library());
        ui.clampSettings();
        state = "loaded";
    }
    saved = pending = ui.settings();
    for (uint32_t i = 0; i < store::kSectors; ++i) {
        if (!sectorIsStale(kRegion, i)) continue;
        const uint32_t irq = save_and_disable_interrupts();  // core 1 isn't running yet
        flash_range_erase(store::kFlashOffset + i * FLASH_SECTOR_SIZE, FLASH_SECTOR_SIZE);
        restore_interrupts(irq);
    }
}

bool loadCalibration(Calibration& c) { return findCalibration(kCalibration, c); }

bool saveCalibration(const Calibration& c) {
    encodeCalibration(c, job.record);
    const StoreSlot slot = nextCalibrationSlot(kCalibration);
    const uint32_t irq = save_and_disable_interrupts();  // core 1 isn't running yet
    if (slot.erase) flash_range_erase(store::kCalibrationOffset, FLASH_SECTOR_SIZE);
    flash_range_program(store::kCalibrationOffset + slot.offset, job.record, FLASH_PAGE_SIZE);
    restore_interrupts(irq);
    return std::memcmp(kCalibration + slot.offset, job.record, sizeof job.record) == 0;
}

void tick(const Ui& ui, bool speaking) {
    const Settings& now = ui.settings();
    if (!sameSettings(now, pending)) {
        pending = now;
        waited = 0;
        failures = 0;
        return;
    }
    if (sameSettings(now, saved)) return;
    if (failures >= kMaxFailures || ++waited < kQuietMs) return;
    if (speaking && waited < kPatienceMs) return;

    job.slot = nextSlot(kRegion);
    if (speaking && job.slot.erase) {  // an erase is a 50 ms gap: only between words
        waited = kPatienceMs - 1000;   // look again in a second
        return;
    }
    encodeSettings(now, ui.library(), kRegion, job.record);
    // Pauses core 1: it reads the words from flash, which is off meanwhile.
    const int rc = flash_safe_execute(writeJob, nullptr, kLockoutMs);
    if (rc == PICO_OK && std::memcmp(kRegion + job.slot.offset, job.record, sizeof job.record) == 0) {
        saved = now;
        state = "saved";
    } else {
        ++failures;
        waited = 0;
        state = "SAVE FAILED";
    }
}

const char* status() { return state; }

}  // namespace storage
