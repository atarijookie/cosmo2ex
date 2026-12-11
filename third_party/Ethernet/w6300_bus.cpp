// W6300 on the W6300-EVB-Pico / -Pico2: quad SPI over PIO + 2 DMA channels. The RP2040 / RP2350 SPI block can't be used,
// the board has SCK on GP17 (= SPI0 CSn function).
//
// Opt-in: only a sketch that calls Ethernet.initW6300() gets this code linked in (gc-sections) - sketches using just
// Ethernet.init() (W5x00 / W6100 boards, e.g. ce_pico_cart, ce_bluescsi) never touch GP15..GP22 the W6300 way.
//
// The W6300 has the W6100 register map, so the library treats it as a W6100 (chip 61), only the bus access goes through
// w6300Xfer() here instead of SPI0 (see W5100Class::setW6300Bus()).
//
// W6300-EVB-Pico pins: CSn GP16, SCK GP17, IO0..IO3 GP18..GP21, RSTn GP22, INTn GP15. RSTn and INTn are not used here
// (no HW reset - soft reset like the W6100, interrupts stay masked - polled).
//
// The QSPI part is based on arduino-pico 5.4.2 libraries/lwIP_w6300/src/wiznet_pio_qspi.c
// (Copyright (c) 2023 Raspberry Pi (Trading) Ltd., SPDX-License-Identifier: BSD-3-Clause), with these differences:
//   - pins fixed to the W6300-EVB-Pico ones, the original gpio_init()-ed an unset irq_pin = GP0
//   - PIO + SM claimed with pio_claim_free_sm_and_add_program_for_gpio_range() (any PIO with free SM and program space)
//   - no printf, CS handled here

#include <Arduino.h>
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/structs/pads_bank0.h"

#include "Ethernet.h"
#include "w5100.h"
#include "w6300_qspi.pio.h"

#define W6300_PIN_CS        16
#define W6300_PIN_SCK       17
#define W6300_PIN_IO0       18      // IO1..IO3 = GP19..GP21
#define W6300_IO_MASK       (0xfu << W6300_PIN_IO0)

// PIO clock = sys clock / 4, 2 PIO cycles per SCK: 16.6 MHz SCK @ 133 MHz (Pico), 18.75 MHz @ 150 MHz (Pico2), 4 bits per SCK
#define W6300_CLKDIV        4

// W6300 opcode: [7:6] mode (2 = quad), [5] write, [4:0] block select (the W6100 BSB from the control byte)
#define W6300_OP_QUAD       0x80
#define W6300_OP_WRITE      0x20

#define W6300_CMD_LEN       7       // opcode (8 bits on IO0 = 4 bytes of nibbles), address (2 B), dummy (1 B)

static PIO  qPio;
static uint qSm;
static uint qOffset;
static int  qDmaOut = -1;
static int  qDmaIn = -1;

// The opcode goes out on IO0 only (1 bit per SCK, IO1..IO3 = 0), the address and the dummy byte in quad mode.
static void mkCmd(uint8_t *p, uint8_t opcode, uint16_t addr)
{
    p[0] = ((opcode >> 7 & 1) << 4) | ((opcode >> 6 & 1) << 0);
    p[1] = ((opcode >> 5 & 1) << 4) | ((opcode >> 4 & 1) << 0);
    p[2] = ((opcode >> 3 & 1) << 4) | ((opcode >> 2 & 1) << 0);
    p[3] = ((opcode >> 1 & 1) << 4) | ((opcode >> 0 & 1) << 0);
    p[4] = addr >> 8;
    p[5] = addr & 0xff;
    p[6] = 0;
}

static void qspiStart(uint wrapEnd, uint32_t xNibbles, uint32_t yBytes)
{
    pio_sm_set_enabled(qPio, qSm, false);
    pio_sm_set_wrap(qPio, qSm, qOffset, qOffset + wrapEnd - 1);
    pio_sm_clear_fifos(qPio, qSm);
    pio_sm_set_pindirs_with_mask(qPio, qSm, W6300_IO_MASK, W6300_IO_MASK);     // IO0..IO3 out
    pio_sm_restart(qPio, qSm);
    pio_sm_clkdiv_restart(qPio, qSm);

    pio_sm_put(qPio, qSm, xNibbles);
    pio_sm_exec(qPio, qSm, pio_encode_out(pio_x, 32));
    pio_sm_put(qPio, qSm, yBytes);
    pio_sm_exec(qPio, qSm, pio_encode_out(pio_y, 32));
    pio_sm_exec(qPio, qSm, pio_encode_jmp(qOffset));
}

static void dmaToPio(const uint8_t *src, uint16_t len)
{
    dma_channel_config c = dma_channel_get_default_config(qDmaOut);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_dreq(&c, pio_get_dreq(qPio, qSm, true));
    dma_channel_configure(qDmaOut, &c, &qPio->txf[qSm], src, len, true);
}

static void qspiRead(uint8_t opcode, uint16_t addr, uint8_t *rx, uint16_t len)
{
    uint8_t cmd[W6300_CMD_LEN];
    mkCmd(cmd, opcode, addr);

    qspiStart(w6300_qspi_offset_read_bits_end, W6300_CMD_LEN * 2 - 1, len - 1);

    dmaToPio(cmd, W6300_CMD_LEN);

    dma_channel_config c = dma_channel_get_default_config(qDmaIn);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_dreq(&c, pio_get_dreq(qPio, qSm, false));
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    dma_channel_configure(qDmaIn, &c, rx, &qPio->rxf[qSm], len, true);

    pio_sm_set_enabled(qPio, qSm, true);
    __compiler_memory_barrier();

    dma_channel_wait_for_finish_blocking(qDmaOut);
    dma_channel_wait_for_finish_blocking(qDmaIn);
    __compiler_memory_barrier();

    pio_sm_set_enabled(qPio, qSm, false);
    pio_sm_exec(qPio, qSm, pio_encode_mov(pio_pins, pio_null));
}

static void qspiWrite(uint8_t opcode, uint16_t addr, const uint8_t *tx, uint16_t len)
{
    uint8_t cmd[W6300_CMD_LEN];
    mkCmd(cmd, opcode, addr);

    qspiStart(w6300_qspi_offset_write_bits_end, ((uint32_t) W6300_CMD_LEN + len) * 2 - 1, 0);
    pio_sm_set_enabled(qPio, qSm, true);

    dmaToPio(cmd, W6300_CMD_LEN);
    dma_channel_wait_for_finish_blocking(qDmaOut);

    if (len) {
        dmaToPio(tx, len);
        dma_channel_wait_for_finish_blocking(qDmaOut);
    }

    // wait till the last nibble is shifted out - the SM stalls on the empty TX FIFO then
    const uint32_t stall = 1u << (PIO_FDEBUG_TXSTALL_LSB + qSm);
    qPio->fdebug = stall;
    while (!(qPio->fdebug & stall)) {
        tight_loop_contents();
    }
    __compiler_memory_barrier();

    pio_sm_set_consecutive_pindirs(qPio, qSm, W6300_PIN_IO0, 4, false);
    pio_sm_exec(qPio, qSm, pio_encode_mov(pio_pins, pio_null));
    pio_sm_set_enabled(qPio, qSm, false);
}

// hdr: the 3 B W6100 SPI frame header - address hi, address lo, control byte (BSB in [7:3], R/W in [2], OM in [1:0])
static void w6300Xfer(const uint8_t *hdr, uint8_t *buf, uint16_t len, bool write)
{
    if (len == 0) {
        return;
    }

    uint8_t opcode = W6300_OP_QUAD | (hdr[2] >> 3) | (write ? W6300_OP_WRITE : 0);
    uint16_t addr = ((uint16_t) hdr[0] << 8) | hdr[1];

    gpio_put(W6300_PIN_CS, 0);
    if (write) {
        qspiWrite(opcode, addr, buf, len);
    } else {
        qspiRead(opcode, addr, buf, len);
    }
    gpio_put(W6300_PIN_CS, 1);
}

bool EthernetClass::initW6300(void)
{
    if (qDmaIn >= 0) {                  // already done
        return true;
    }

    gpio_init(W6300_PIN_CS);
    gpio_put(W6300_PIN_CS, 1);
    gpio_set_dir(W6300_PIN_CS, GPIO_OUT);

    if (!pio_claim_free_sm_and_add_program_for_gpio_range(&w6300_qspi_program, &qPio, &qSm, &qOffset, W6300_PIN_CS, 6, true)) {
        return false;
    }

    qDmaOut = dma_claim_unused_channel(false);
    qDmaIn = dma_claim_unused_channel(false);
    if (qDmaOut < 0 || qDmaIn < 0) {
        if (qDmaOut >= 0) dma_channel_unclaim(qDmaOut);
        if (qDmaIn >= 0) dma_channel_unclaim(qDmaIn);
        qDmaOut = qDmaIn = -1;
        pio_remove_program_and_unclaim_sm(&w6300_qspi_program, qPio, qSm, qOffset);
        return false;
    }

    pio_sm_config c = w6300_qspi_program_get_default_config(qOffset);
    sm_config_set_clkdiv_int_frac(&c, W6300_CLKDIV, 0);
    sm_config_set_out_pins(&c, W6300_PIN_IO0, 4);
    sm_config_set_in_pins(&c, W6300_PIN_IO0);
    sm_config_set_set_pins(&c, W6300_PIN_IO0, 4);
    sm_config_set_sideset_pins(&c, W6300_PIN_SCK);
    sm_config_set_in_shift(&c, false, true, 8);
    sm_config_set_out_shift(&c, false, true, 8);

    // SCK: 12 mA, fast slew
    hw_write_masked(&pads_bank0_hw->io[W6300_PIN_SCK], (uint) PADS_BANK0_GPIO0_DRIVE_VALUE_12MA << PADS_BANK0_GPIO0_DRIVE_LSB, PADS_BANK0_GPIO0_DRIVE_BITS);
    hw_write_masked(&pads_bank0_hw->io[W6300_PIN_SCK], 1u << PADS_BANK0_GPIO0_SLEWFAST_LSB, PADS_BANK0_GPIO0_SLEWFAST_BITS);

    hw_set_bits(&qPio->input_sync_bypass, W6300_IO_MASK);
    pio_sm_set_config(qPio, qSm, &c);
    pio_sm_set_consecutive_pindirs(qPio, qSm, W6300_PIN_SCK, 1, true);

    pio_gpio_init(qPio, W6300_PIN_SCK);
    gpio_pull_down(W6300_PIN_SCK);

    for (uint pin = W6300_PIN_IO0; pin < W6300_PIN_IO0 + 4; pin++) {
        pio_gpio_init(qPio, pin);
        gpio_set_pulls(pin, false, true);               // pull-down
        gpio_set_input_hysteresis_enabled(pin, true);
    }

    W5100Class::setW6300Bus(w6300Xfer);
    return true;
}
