#ifndef __CART_PROTOCOL_H__
#define __CART_PROTOCOL_H__

#include <Arduino.h>

// The command protocol over the cartridge port (own, the idea from SidecarT) - TODO.md step 2.
//
// Atari -> Pico: ROM3 ($FB0000 - $FBFFFF) only. A word W is sent as a byte read of $FB0000 + W (the Atari can't write to
// the cartridge port, the address carries the data). Frame:
//      PROTO_MAGIC1, PROTO_MAGIC2, cmd, token high, token low, n (payload words), payload[n], checksum
//      checksum = 16 bit sum of cmd, token high, token low, n and the payload words
// A frame that stops for more than PROTO_RESTART_US is dropped, the parser waits for the magic again.
//
// Pico -> Atari: ROM4 ($FA0000 - $FAFFFF) only - the Atari never reads ROM3 for anything else than sending, so its polls
// and copies never get into the parser. Reply block at PROTO_BLOCK_OFFSET:
//      +0  token (long)  - the token of the frame this reply is for, written last (low word, then high word)
//      +4  status (word) - PROTO_ST_*
//      +6  length (word) - reply data bytes at PROTO_DATA_OFFSET
//      +8  signature 'CECA' (long), +12 protocol version (word) - always there, for detecting the device
//      +14 SCSI status byte (word) of PROTO_CMD_CE
//      +16 data offset (word) - where the reply data starts, from PROTO_DATA_OFFSET (0 or PROTO_HALF, see PROTO_CMD_CE)
// The Atari waits till the token equals its own one (a new token differs from the last one in both words, so a torn read
// of the long never matches), then reads status, length, data.
//
// The payload of the frame is stored at PROTO_DATA_OFFSET of ROM4 too (the reply of ECHO is the payload itself).
//
// Keep in sync with cart_image/cart_test.s (and the Atari driver later).

#define PROTO_MAGIC1            0xCA7E
#define PROTO_MAGIC2            0x5EC7
#define PROTO_RESTART_US        100000

#define PROTO_BLOCK_OFFSET      0x4000      // ROM4 offsets
#define PROTO_DATA_OFFSET       0x4200
#define PROTO_DATA_MAX          (0x10000 - PROTO_DATA_OFFSET)   // 48640 B = 95 sectors
#define PROTO_SIGNATURE         0x43454341  // 'CECA'
#define PROTO_VERSION           1

// commands
#define PROTO_CMD_NOP           0x0000      // reply: status only
#define PROTO_CMD_ECHO          0x0001      // reply data = the payload
#define PROTO_CMD_INFO          0x0002      // reply data = PROTO_INFO_LONGS counters
#define PROTO_CMD_STATS_CLEAR   0x0003      // zero the counters (this frame's words are counted already, so not in them)
#define PROTO_CMD_BOOT_STATUS   0x0004      // reply data: status code (word, BOOTST_* of boot_status.h, 8 = connected),
                                            // own IP (4 B), host IP (4 B) - for the cartridge boot loader
#define PROTO_CMD_CE            0x0010      // a CosmosEx (ACSI style) command for the host, see below
#define PROTO_CMD_CE_CONTINUE   0x0011      // after PROTO_ST_MORE: the read data is copied, send the next part
#define PROTO_CMD_CE_DATA       0x0012      // after PROTO_ST_NEED_DATA: the next part of the write data (0 words: no more)

// PROTO_CMD_CE payload: word 0 = CDB length in bytes (6 - 14), words 1 - 7 = the CDB (14 bytes, ACSI form: ID in the
// top 3 bits of byte 0 - any ID, the host maps it to the CE device's one - 0x1F + ICD byte for the long ones), then the first part of the data to write (up to
// PROTO_CE_WRITE_MAX). The host asks for the write data with DATA_WRITE, in any parts.
//
// Replies (the SCSI status byte at +14 of the block, the data at PROTO_DATA_OFFSET + the offset at +16):
//   PROTO_ST_OK        - done: status byte from the host, length = the (last part of the) read data
//   PROTO_ST_MORE      - a half of the reply area is full of read data (length): copy it, then PROTO_CMD_CE_CONTINUE.
//                        Read data is double buffered: the 2 halves (PROTO_HALF each) take turns, the Pico fills one
//                        from the host while the Atari copies the other - so the copy hides the network time.
//   PROTO_ST_NEED_DATA - the host wants more write data than the Pico has: PROTO_CMD_CE_DATA with the next part (up to
//                        PROTO_DATA_MAX; length = what the host still asks for now, max 65535)
//   PROTO_ST_HOST_TIMEOUT after CE_HOST_TIMEOUT_MS without anything from the host. The Pico drops the command when the
//   Atari doesn't answer MORE / NEED_DATA in CE_ATARI_TIMEOUT_MS (a new PROTO_CMD_CE drops it too).
#define PROTO_HALF              (PROTO_DATA_MAX / 2)            // 24320 B - a read data half
#define PROTO_CE_HEADER_WORDS   8
#define PROTO_CE_WRITE_MAX      (PROTO_DATA_MAX - 2 * PROTO_CE_HEADER_WORDS)    // 48624 B = 94 sectors (+ 496 B)
#define CE_HOST_TIMEOUT_MS      3000
#define CE_ATARI_TIMEOUT_MS     3000

// status
#define PROTO_ST_OK             0
#define PROTO_ST_BAD_CHECKSUM   1
#define PROTO_ST_UNKNOWN_CMD    2
#define PROTO_ST_TOO_LONG       3
#define PROTO_ST_NOT_CONNECTED  4           // CE: not connected to the host (yet)
#define PROTO_ST_NO_DEVICE      5           // CE: not used any more (was: this ID isn't enabled on the host)
#define PROTO_ST_HOST_TIMEOUT   6           // CE: the host didn't finish the command in time
#define PROTO_ST_BUSY           7           // CE: the previous command is still running (till its host timeout)
#define PROTO_ST_BAD_CDB        8           // CE: wrong CDB length
#define PROTO_ST_MORE           9           // CE: read data in the reply area, more follows - see above
#define PROTO_ST_NEED_DATA      10          // CE: send more write data - see above
#define PROTO_ST_BAD_SEQUENCE   11          // CE: CONTINUE / DATA when not asked for

// IKBD emulation block - ROM4 $FA3C00, read only by the Atari, separate from the command protocol (no ROM3 frames, no
// FLOCK - CE_DD's VBL polls it at any time, also in the middle of a command). Filled by ikbd_cart.cpp from the IKBD byte
// stream of the host (the same one an IKBD device gets). Words, big endian as the Atari reads them:
//      +0  magic 'CEIK' (long)
//      +4  epoch - new on every Pico start: the Atari takes the current values as its base again, injects nothing old
//      +6  seq - odd while the Pico changes the block. The Atari reads seq, the data, seq again; uses it when both equal
//          and even, else tries on the next VBL
//      +8  mouse X total, +10 mouse Y total - sums of the relative mouse packets, wrapping; the Atari sends the difference
//          to its last read as mouse packets (so nothing is lost if it reads late, nothing overflows)
//      +12 mouse buttons - low byte = bits 0..1 of the relative mouse packet header ($F8 | buttons)
//      +14 joystick 0 state, +16 joystick 1 state - low byte = the byte of the $FE / $FF joystick event packet
//      +18 key write counter - keys written to the ring so far (wrapping)
//      +20 key ring - CART_IKBD_KEYS words, low byte = the key byte (make or break code), entry = counter % CART_IKBD_KEYS
// The Atari keeps its own key read counter; it starts again from the write counter when more than CART_IKBD_KEYS are
// waiting (it was not reading).
#define CART_IKBD_OFFSET        0x3C00      // ROM4 offset - the test pattern of cart_bus.h ends here
#define CART_IKBD_MAGIC         0x4345494B  // 'CEIK'
#define CART_IKBD_KEYS          128

#define CART_IKBD_W_MAGIC       0           // word indexes
#define CART_IKBD_W_EPOCH       2
#define CART_IKBD_W_SEQ         3
#define CART_IKBD_W_MOUSE_X     4
#define CART_IKBD_W_MOUSE_Y     5
#define CART_IKBD_W_BUTTONS     6
#define CART_IKBD_W_JOY0        7
#define CART_IKBD_W_JOY1        8
#define CART_IKBD_W_KEY_COUNT   9
#define CART_IKBD_W_KEYS        10
#define CART_IKBD_BYTES         (2 * (CART_IKBD_W_KEYS + CART_IKBD_KEYS))

// reply of PROTO_CMD_INFO - big endian longs on the Atari side
#define PROTO_INFO_LONGS        9           // frames ok, bad checksum, too long, dropped (restart), ring nearly full,
                                            // ROM3 words, odd ROM3 words, late ring slots, firmware version (v[0] << 16 | v[1])

void cartProtocolInit(void);                // core 1, after cartBusInit()
void cartProtocolPoll(void);                // core 1 loop - parses the served addresses, answers complete frames
void cartProtocolLogStats(void);            // debug output when the counters changed

void cartProtocolHostPoll(void);            // core 1 loop: data / status / write requests from the host (via core 0)
void cartProtocolCeProcess(void);           // core 1 loop: sends the write data to the host, timeouts
bool cartProtocolCeBusy(void);              // a PROTO_CMD_CE is running - nothing else may go to the host meanwhile

#endif
