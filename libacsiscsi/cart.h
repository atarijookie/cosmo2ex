#ifndef _CART_H_
#define _CART_H_

#include <stdint.h>

// CosmosEx on the cartridge port (ce_pico_cart): the ACSI style commands go to the Pico as frames of ROM3 reads, the
// replies come from ROM4. Protocol: ce_pico_cart/cart_protocol.h - keep the numbers below in sync with it.

uint8_t cartIsPresent(void);        // supervisor: the Pico's reply block is there (signature 'CECA' at $FA4008)

void cart_cmd(uint8_t readNotWrite, uint8_t *cmd, uint8_t cmdLength, uint8_t *buffer, uint16_t sectorCount);

// cart_asm.s
void cartSendFrame(uint32_t cmd, uint32_t token, const uint8_t* hdr, uint32_t hdrBytes, const uint8_t* data, uint32_t dataBytes);
void cartCopyIn(uint8_t* dst, uint32_t offset, uint32_t bytes);     // from the reply data area + offset

#endif
