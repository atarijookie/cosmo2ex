#include <Arduino.h>

#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/structs/bus_ctrl.h"
#include "hardware/clocks.h"

#include "defs.h"
#include "utils.h"
#include "cart_bus.h"
#include "cart_bus.pio.h"
#include "cart_test_image.h"

// The bus timing in cart_bus.pio is counted in PIO cycles = CPU cycles. The data has to be on the Atari bus well before
// the 68000 latches it - set "CPU Speed" in the Arduino IDE Tools menu to 225 MHz (overclock), see ce_pico_cart.ino.
#if F_CPU < 200000000
    #error "ce_pico_cart needs CPU Speed 225 MHz (Tools menu) - the cartridge bus is too slow at the default clock"
#endif

#if (PIN_WRITE != PIN_READ + 1) || (PIN_ROM4 != ROM4_GPIO) || (PIN_ROM3 != ROM3_GPIO) || (PIN_BUS_BASE != 0)
    #error "the pins in defs.h don't match cart_bus.pio"
#endif

// Both windows in RAM, each 64 kB aligned: the PIO makes the RAM address as (window address >> 16) << 16 | Atari address.
// The arrays can't move, the PIO + DMA read them all the time.
uint16_t cartWindow[2][CART_WIN_WORDS] __attribute__((aligned(65536)));

static PIO  cartPio = pio1;             // pio0 may have the LOG_LED debug UART
static int  smEdgeRom4 = -1;
static int  smEdgeRom3 = -1;
static int  smBus = -1;
static int  dmaAddr = -1;               // RX FIFO (the address) -> read address of dmaLookup, which starts it
static int  dmaLookup = -1;             // 16 bit word at that address -> TX FIFO, then starts dmaLog
static int  dmaLog = -1;                // the address dmaLookup used -> cartAddrRing, then restarts dmaAddr

// Every served address (RAM address = window base | Atari offset), written by dmaLog after the data is on its way to
// the PIO - so logging costs the bus cycle nothing. The ring wraps by the DMA ring feature (needs the alignment).
// cartAddrRingWritePos() tells where the DMA will write next, the reader (cart_protocol.cpp) follows it.
uint32_t cartAddrRing[CART_ADDR_RING_ENTRIES] __attribute__((aligned(CART_ADDR_RING_ENTRIES * 4)));

static void busPinsInit(void)
{
    // READ + WRITE H (both buffer groups off) before they become outputs - the 10k pull-ups hold them H till now
    pio_sm_set_pins_with_mask(cartPio, smBus, (1u << PIN_READ) | (1u << PIN_WRITE), (1u << PIN_READ) | (1u << PIN_WRITE));
    pio_sm_set_consecutive_pindirs(cartPio, smBus, PIN_READ, 2, true);
    pio_gpio_init(cartPio, PIN_READ);
    pio_gpio_init(cartPio, PIN_WRITE);

    // the bus: inputs till the PIO makes them outputs, fast edges
    pio_sm_set_consecutive_pindirs(cartPio, smBus, PIN_BUS_BASE, BUS_PIN_COUNT, false);
    for(int i=0; i<BUS_PIN_COUNT; i++) {
        pio_gpio_init(cartPio, PIN_BUS_BASE + i);
        gpio_set_slew_rate(PIN_BUS_BASE + i, GPIO_SLEW_RATE_FAST);
        gpio_set_drive_strength(PIN_BUS_BASE + i, GPIO_DRIVE_STRENGTH_8MA);
        gpio_disable_pulls(PIN_BUS_BASE + i);
    }

    // /ROM3 + /ROM4 come from IC4 (always driven while the Atari is on) - the pull-ups only for the time it's off
    const uint romPins[2] = {PIN_ROM4, PIN_ROM3};
    for(int i=0; i<2; i++) {
        gpio_init(romPins[i]);
        gpio_set_dir(romPins[i], GPIO_IN);
        gpio_pull_up(romPins[i]);
    }
}

static bool claimAll(void)
{
    smEdgeRom4 = pio_claim_unused_sm(cartPio, false);
    smEdgeRom3 = pio_claim_unused_sm(cartPio, false);
    smBus      = pio_claim_unused_sm(cartPio, false);
    dmaAddr    = dma_claim_unused_channel(false);
    dmaLookup  = dma_claim_unused_channel(false);
    dmaLog     = dma_claim_unused_channel(false);

    if(smEdgeRom4 < 0 || smEdgeRom3 < 0 || smBus < 0 || dmaAddr < 0 || dmaLookup < 0 || dmaLog < 0) {
        debug("cartBusInit: no free PIO SM / DMA channel (SM %d %d %d, DMA %d %d %d)\n", smEdgeRom4, smEdgeRom3, smBus, dmaAddr, dmaLookup, dmaLog);
        return false;
    }

    if(!pio_can_add_program(cartPio, &cart_rom_edge_program) || !pio_can_add_program(cartPio, &cart_bus_program)) {
        debug("cartBusInit: no space for the PIO programs\n");
        return false;
    }

    return true;
}

bool cartBusInit(void)
{
    if(!claimAll()) {
        return false;
    }

    uint offsetEdge = pio_add_program(cartPio, &cart_rom_edge_program);
    uint offsetBus  = pio_add_program(cartPio, &cart_bus_program);

    busPinsInit();

    // the DMA has to win against the CPUs, the bus cycle waits for it
    bus_ctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    // the bus state machine - gets the 2 window bases first
    cart_bus_program_init(cartPio, smBus, offsetBus, PIN_BUS_BASE, PIN_READ, PIN_ROM4);
    pio_sm_clear_fifos(cartPio, smBus);
    pio_sm_set_enabled(cartPio, smBus, true);
    pio_sm_put_blocking(cartPio, smBus, ((uint32_t) &cartWindow[CART_WIN_ROM4][0]) >> 16);
    pio_sm_put_blocking(cartPio, smBus, ((uint32_t) &cartWindow[CART_WIN_ROM3][0]) >> 16);

    // DMA: log - the read address of dmaLookup (it doesn't increment, so it's still the served address) -> the ring,
    // then restart dmaAddr. Unpaced, started by dmaLookup's chain.
    memset(cartAddrRing, 0, sizeof(cartAddrRing));
    dma_channel_config cLog = dma_channel_get_default_config(dmaLog);
    channel_config_set_transfer_data_size(&cLog, DMA_SIZE_32);
    channel_config_set_read_increment(&cLog, false);
    channel_config_set_write_increment(&cLog, true);
    channel_config_set_ring(&cLog, true, CART_ADDR_RING_BITS);      // wrap the write address
    channel_config_set_chain_to(&cLog, dmaAddr);
    channel_config_set_high_priority(&cLog, true);
    dma_channel_configure(dmaLog, &cLog, cartAddrRing, &dma_hw->ch[dmaLookup].read_addr, 1, false);

    // DMA: lookup - the word at the address it got (the write of the read address starts it) -> TX FIFO, then dmaLog
    dma_channel_config cLookup = dma_channel_get_default_config(dmaLookup);
    channel_config_set_transfer_data_size(&cLookup, DMA_SIZE_16);
    channel_config_set_read_increment(&cLookup, false);
    channel_config_set_write_increment(&cLookup, false);
    channel_config_set_dreq(&cLookup, pio_get_dreq(cartPio, smBus, true));
    channel_config_set_chain_to(&cLookup, dmaLog);
    channel_config_set_high_priority(&cLookup, true);
    dma_channel_configure(dmaLookup, &cLookup, &cartPio->txf[smBus], NULL, 1, false);

    // DMA: address - RX FIFO -> read address of dmaLookup (the trigger alias)
    dma_channel_config cAddr = dma_channel_get_default_config(dmaAddr);
    channel_config_set_transfer_data_size(&cAddr, DMA_SIZE_32);
    channel_config_set_read_increment(&cAddr, false);
    channel_config_set_write_increment(&cAddr, false);
    channel_config_set_dreq(&cAddr, pio_get_dreq(cartPio, smBus, false));
    channel_config_set_high_priority(&cAddr, true);
    dma_channel_configure(dmaAddr, &cAddr, &dma_hw->ch[dmaLookup].al3_read_addr_trig, &cartPio->rxf[smBus], 1, true);

    // the edge detectors last - from now on the bus cycles get answered
    cart_rom_edge_program_init(cartPio, smEdgeRom4, offsetEdge, PIN_ROM4);
    cart_rom_edge_program_init(cartPio, smEdgeRom3, offsetEdge, PIN_ROM3);
    pio_set_sm_mask_enabled(cartPio, (1u << smEdgeRom4) | (1u << smEdgeRom3), true);

    debug("cartBusInit: ROM4 window at %08X, ROM3 at %08X, clock %u MHz\n", (uint32_t) &cartWindow[CART_WIN_ROM4][0],
          (uint32_t) &cartWindow[CART_WIN_ROM3][0], (unsigned) (clock_get_hz(clk_sys) / 1000000));
    return true;
}

void cartBusStop(void)
{
    if(smBus < 0) {
        return;
    }

    pio_set_sm_mask_enabled(cartPio, (1u << smEdgeRom4) | (1u << smEdgeRom3) | (1u << smBus), false);
    dma_channel_abort(dmaAddr);
    dma_channel_abort(dmaLookup);
    dma_channel_abort(dmaLog);

    pio_sm_set_pins_with_mask(cartPio, smBus, (1u << PIN_READ) | (1u << PIN_WRITE), (1u << PIN_READ) | (1u << PIN_WRITE));
    pio_sm_set_consecutive_pindirs(cartPio, smBus, PIN_BUS_BASE, BUS_PIN_COUNT, false);
}

uint32_t __not_in_flash_func(cartAddrRingWritePos)(void)
{
    return (dma_hw->ch[dmaLog].write_addr - (uint32_t) cartAddrRing) / 4;
}

uint32_t cartWindowBase(int window)
{
    return (uint32_t) &cartWindow[window][0];
}

void cartPutBytes(int window, uint32_t offset, const uint8_t* data, uint32_t len)
{
    uint16_t* dst = &cartWindow[window][offset / 2];

    for(uint32_t i=0; i<len; i += 2) {
        *dst++ = (((uint16_t) data[i]) << 8) | data[i + 1];
    }
}

uint16_t cartPatternWord(int window, uint32_t offset)
{
    uint16_t idx  = offset / 2;
    uint16_t rol7 = (uint16_t) ((idx << 7) | (idx >> 9));
    uint16_t salt = (window == CART_WIN_ROM4) ? CART_TEST_SALT_ROM4 : CART_TEST_SALT_ROM3;

    return idx ^ rol7 ^ salt;
}

void cartBusFillTestImage(void)
{
    static_assert(sizeof(cartTestImage) <= CART_TEST_PATTERN_START, "test cartridge code overlaps the pattern");

    memset(cartWindow[CART_WIN_ROM4], 0, sizeof(cartWindow[CART_WIN_ROM4]));
    cartPutBytes(CART_WIN_ROM4, 0, cartTestImage, sizeof(cartTestImage));

    for(uint32_t offset = CART_TEST_PATTERN_START; offset < CART_TEST_PATTERN_END; offset += 2) {     // below the reply block
        cartWindow[CART_WIN_ROM4][offset / 2] = cartPatternWord(CART_WIN_ROM4, offset);
    }

    for(uint32_t offset = 0; offset < 2 * CART_WIN_WORDS; offset += 2) {
        cartWindow[CART_WIN_ROM3][offset / 2] = cartPatternWord(CART_WIN_ROM3, offset);
    }
}
