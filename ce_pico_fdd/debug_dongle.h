#ifndef __DEBUG_DONGLE_H__
#define __DEBUG_DONGLE_H__

bool debugDongleDetect(void);       // first thing in setup() - SV1 pin 2-3 loopback = debug output to KEYB_TX, sets debugToIkbd

#endif
