/*
    ce_cart - the CosmosEx cartridge (ce_pico_cart firmware, built for the host) as a library for an emulator.

    The emulator maps it at $FA0000 - $FBFFFF and passes every read there to ceCartRead():
    - ROM4 ($FA0000 - $FAFFFF): the word from the cartridge window (boot loader, reply block, read data, IKBD block),
    - ROM3 ($FB0000 - $FBFFFF): a command word for the device (the address is the data), see ce_pico_cart/cart_protocol.h.

    Timing: the device runs in its own threads, the emulated machine much faster than real time. So when the Atari reads
    the token of the reply block after it sent a frame, ceCartRead() waits (CE_CART_WAIT ms at most, default 10000) till
    the device has replied to that frame - a host round trip then costs the Atari no emulated time.

    Configuration - environment variables as ce_dev.h: CE_HOST, CE_MAC, CE_IP, CE_LOG, CE_DEBUG.
*/
#ifndef __CE_CART_H__
#define __CE_CART_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int ceCartStart(void);                  // start the device threads, once per process; 1: running
int ceCartIsConnected(void);            // connected to the CE host
int ceCartIsConfigured(void);           // connected, and the host sent its config

// One bus read: offset from $FA0000 (0 - $1FFFF), bit 0 = the byte (odd: /UDS H). Returns the 16 bit word, bits 15..8
// = the byte at the even address. ROM3 reads return 0.
uint16_t ceCartRead(uint32_t offset);

#ifdef __cplusplus
}
#endif

#endif
