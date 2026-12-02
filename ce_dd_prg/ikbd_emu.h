#ifndef _IKBD_EMU_H_
#define _IKBD_EMU_H_

#include <stdint.h>

// IKBD emulation through the cartridge (ce_pico_cart): keyboard / mouse / joysticks of the host - its IKBD byte stream,
// kept by the Pico in the IKBD block of ROM4 (ce_pico_cart/cart_protocol.h) - passed to TOS from the VBL:
//   mouse    -> Kbdvbase()->mousevec with a relative mouse packet (GEM gets it there)
//   joystick -> Kbdvbase()->joyvec with a joystick packet
//   keys     -> kbdvec (the long before Kbdvbase(), TOS 2.00+ and EmuTOS) - TOS does shift states, layout, repeat.
//               TOS 1.x has no kbdvec (its key handling is inside the ACIA interrupt), so there it's done here: shift
//               state, Keytbl() translation, the keyboard Iorec, repeat - see tos1Key() in ikbd_emu.c.
// Only for software that goes through these TOS vectors (GEM, TOS programs), next to the ST's own keyboard.
// On / off: byte 4 of the screenshot config (screen.c pollConfig(), every 3 s) - IKBD_EMULATION of the device on host.

extern uint8_t ikbdEmuEnabled;      // set by pollConfig()

void ikbdEmuInit(void);             // supervisor - after the device is found (only does something on the cartridge)
void ikbdEmuVbl(void);              // every VBL (screenirq.s), supervisor - doesn't send any command, only reads ROM4

#endif
