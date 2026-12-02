#include <Arduino.h>

#include "cart_bus.h"

// The big aligned arrays of the cartridge bus. In .uninitialized_data - placed after .bss by arduino-pico's linker script:
// in .bss (SORT_BY_ALIGNMENT) the 64 kB aligned window went first and the RAM below its alignment (~58 kB) was padding,
// the heap had ~16 kB left. Not zeroed at boot - cartBusFillTestImage() fills the window, cartBusInit() clears the ring.

// The ROM4 window in RAM, 64 kB aligned: the PIO makes the RAM address as (window address >> 16) << 16 | Atari address.
// The array can't move, the PIO + DMA read it all the time. ROM3: CART_ROM3_BASE, see cart_bus.h.
uint16_t cartWindow[1][CART_WIN_WORDS] __attribute__((section(".uninitialized_data.cartWindow"), aligned(65536)));

// Every served address (RAM address = window base | Atari offset), written by dmaLog after the data is on its way to
// the PIO - so logging costs the bus cycle nothing. The ring wraps by the DMA ring feature (needs the alignment).
uint32_t cartAddrRing[CART_ADDR_RING_ENTRIES] __attribute__((section(".uninitialized_data.cartAddrRing"), aligned(CART_ADDR_RING_ENTRIES * 4)));
