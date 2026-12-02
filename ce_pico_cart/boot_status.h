#ifndef __BOOT_STATUS_H__
#define __BOOT_STATUS_H__

#include <Arduino.h>

// Boot status - the network / host state, for the cartridge boot loader to show on the Atari while the device isn't
// connected to the host (PROTO_CMD_BOOT_STATUS, cart_protocol.h).

#define BOOTST_STARTING         1       // setup, before the ethernet init
#define BOOTST_NO_ETHERNET      2       // ethernet chip not found (halted)
#define BOOTST_NO_LINK          3       // ethernet cable not connected
#define BOOTST_WAIT_IP          4       // waiting for an IP address from DHCP
#define BOOTST_NO_DHCP          5       // no answer from DHCP, retrying
#define BOOTST_SEARCHING        6       // got IP, looking for the host
#define BOOTST_CONNECTING       7       // host found, connecting to it
#define BOOTST_CONNECTED        8       // connected to the host - not stored, PROTO_CMD_BOOT_STATUS reports it

// core 0
void bootStatusSet(uint8_t code, const uint8_t* hostIp = NULL);     // hostIp: for BOOTST_CONNECTING
void bootStatusSetOwnIp(const uint8_t* ip);

// any core
uint8_t bootStatusGet(uint8_t* ownIp, uint8_t* hostIp);    // code, IPs copied (4 B each)

#endif
