#ifndef __IKBD_CART_H__
#define __IKBD_CART_H__

#include <Arduino.h>

// IKBD emulation through the cartridge: the host's IKBD core sends the same IKBD byte stream it sends to an IKBD device
// (keys, relative mouse packets, joystick events - from the web UI, USB devices on the host, the Android app). There are
// no keyboard wires here, so the stream goes into the IKBD block of ROM4 (cart_protocol.h), where CE_DD's VBL reads it
// and passes it to TOS - when IKBD emulation is enabled for this device in the web UI (ikbd.html).

void ikbdCartInit(void);        // core 1, before it serves the bus (after cartBusFillTestImage()) - fills the block
void ikbdCartProcess(void);     // core 0 loop - connection to the host's IKBD core, its data into the block

#endif
