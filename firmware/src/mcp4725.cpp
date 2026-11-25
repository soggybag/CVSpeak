#include "mcp4725.h"

namespace mcp4725 {

namespace {
uint32_t aborts = 0;

uint16_t toCode(float x) {
    const float s = 2048.f + x * 2047.f;
    return static_cast<uint16_t>(s > 4095.f ? 4095.f : (s < 0.f ? 0.f : s));
}

// Fast-write command: [0 0 PD1 PD0 D11..D8] [D7..D0], power-down bits 00.
void bytes(uint16_t code, uint8_t out[2]) {
    out[0] = static_cast<uint8_t>((code >> 8) & 0x0F);
    out[1] = static_cast<uint8_t>(code & 0xFF);
}

void clearAbort(i2c_hw_t* hw) {
    if (hw->raw_intr_stat & I2C_IC_RAW_INTR_STAT_TX_ABRT_BITS) {
        (void)hw->clr_tx_abrt;  // reading clears it and releases the TX FIFO
        ++aborts;
    }
}
}  // namespace

uint8_t init(i2c_inst_t* i2c) {
    uint8_t b[2];
    bytes(toCode(0.f), b);
    // The last write leaves the hardware's target address on the DAC, which
    // write() relies on, so stop at the first address that answers.
    for (uint8_t addr = 0x60; addr <= 0x67; ++addr)
        if (i2c_write_blocking(i2c, addr, b, 2, false) == 2) return addr;
    return 0;
}

bool write(i2c_inst_t* i2c, float x) {
    i2c_hw_t* hw = i2c_get_hw(i2c);
    clearAbort(hw);
    if (i2c_get_write_available(i2c) < 2) return false;
    uint8_t b[2];
    bytes(toCode(x), b);
    // The target address was set by init(). A START is sent automatically
    // after the previous STOP; STOP on the last byte ends this sample.
    hw->data_cmd = b[0];
    hw->data_cmd = b[1] | I2C_IC_DATA_CMD_STOP_BITS;
    return true;
}

uint32_t takeAborts(i2c_inst_t* i2c) {
    clearAbort(i2c_get_hw(i2c));
    const uint32_t n = aborts;
    aborts = 0;
    return n;
}

}  // namespace mcp4725
