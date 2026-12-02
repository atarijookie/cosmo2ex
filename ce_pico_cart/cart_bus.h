#ifndef __CART_BUS_H__
#define __CART_BUS_H__

#include <Arduino.h>

// The Atari cartridge port emulation - ROM4 ($FA0000 - $FAFFFF) and ROM3 ($FB0000 - $FBFFFF), served from RAM by PIO
// + DMA without the CPU, see cart_bus.pio.
//
// cartWindow[CART_WIN_ROM4]: 32768 words, word i = Atari address $FA0000 + 2 * i, in the Atari order: bits 15..8 = the
// byte at the even address. cartPutBytes() converts from a big endian byte buffer.
//
// ROM3 ($FB0000) has no RAM of its own: it only carries the commands (the address is the data, see cart_protocol.h),
// what it returns doesn't matter. Its base is CART_ROM3_BASE - the start of the Pico's RAM, only ever read - so the
// served addresses still tell ROM3 from ROM4 apart (cartAddrRing), and the 64 kB are free (STinG, sting_net.cpp).

#define CART_WIN_ROM4       0
#define CART_WIN_ROM3       1
#define CART_WIN_WORDS      32768

// ROM4 layout: cartridge code 0x0000 - 0x3fff (code below 0x2000, the test pattern 0x2000 - 0x3fff), the protocol reply
// block + data from 0x4000 - see cart_protocol.h.
#define CART_TEST_PATTERN_START     0x2000      // ROM4 offset of the test pattern - see cart_image/cart_test.s
#define CART_TEST_PATTERN_END       0x3C00      // the IKBD emulation block after it (cart_protocol.h)
#define CART_TEST_SALT_ROM4         0xa55a
#define CART_ROM3_BASE              0x20000000  // see above - must not be the ROM4 window (64 kB aligned)

extern uint16_t cartWindow[1][CART_WIN_WORDS];

// all served addresses (RAM address of the word), written by DMA - see cart_bus.cpp
#define CART_ADDR_RING_BITS         13          // 8 kB = 2048 entries, ~2 ms of back to back bus cycles
#define CART_ADDR_RING_ENTRIES      (1 << (CART_ADDR_RING_BITS - 2))
extern uint32_t cartAddrRing[CART_ADDR_RING_ENTRIES];
uint32_t cartAddrRingWritePos(void);            // index of the entry the DMA writes next
uint32_t cartWindowBase(int window);            // RAM address of the window (ROM3: CART_ROM3_BASE)

bool cartBusInit(void);         // core 1: pins, PIO, DMA - starts answering the bus. false: no free PIO / DMA
void cartBusStop(void);         // both buffer groups off, bus pins as inputs

void cartPutBytes(int window, uint32_t offset, const uint8_t* data, uint32_t len);     // offset, len: even

uint16_t cartPatternWord(int window, uint32_t offset);    // the test pattern word at this window offset
void cartBusFillTestImage(void);                          // test cartridge (cart_image/) + pattern - TODO.md step 1

#endif
