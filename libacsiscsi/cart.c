//--------------------------------------------------
// CosmosEx on the cartridge port (ce_pico_cart) - the IF_CART interface of hdIf.
//
// Commands: a PROTO_CMD_CE frame (CDB + the first part of the write data) sent as ROM3 reads, see cart_asm.s. The Pico
// passes the CDB to the CE host and replies through ROM4 when the host is done: reply block at $FA4000 (token, status,
// length, SCSI status), data at $FA4200. Bigger transfers than the reply area (47.5 kB) go in parts: the Pico says
// MORE (read: copy this part, then CONTINUE) or NEED_DATA (write: send the next part in a CE_DATA frame).
// Protocol: ce_pico_cart/cart_protocol.h.
//
// Runs in supervisor mode (as acsi_cmd). On 68020 / 68030 the data cache is flushed before each read of the reply
// block and before copying the data - the Pico changes them behind the CPU's back.
//
// FLOCK ($43E) is set for the whole command (all its parts): other programs' code running from interrupts (e.g. CE_DD's
// screencast VBL - a separate program with its own copy of this library and mutex) checks it and must not send its own
// command between our parts. Unlike acsi_cmd it doesn't wait for FLOCK to be free - see cart_cmd().

#include <mint/sysbind.h>
#include <stdint.h>

#include "acsi.h"
#include "hdd_if.h"
#include "stdlib.h"
#include "cart.h"

// keep in sync with ce_pico_cart/cart_protocol.h
#define PROTO_CMD_CE            0x0010
#define PROTO_CMD_CE_CONTINUE   0x0011
#define PROTO_CMD_CE_DATA       0x0012

#define PROTO_ST_OK             0
#define PROTO_ST_BUSY           7
#define PROTO_ST_MORE           9
#define PROTO_ST_NEED_DATA      10

#define PROTO_DATA_MAX          48640           // the reply / write data area
#define PROTO_CE_WRITE_MAX      48624           // the first write part (after the 16 B CE header)
#define PROTO_SIGNATURE         0x43454341      // 'CECA'

#define REPLY_TOKEN     ((volatile uint32_t *) 0xFA4000)
#define REPLY_STATUS    ((volatile uint16_t *) 0xFA4004)
#define REPLY_LENGTH    ((volatile uint16_t *) 0xFA4006)
#define REPLY_SIGNATURE ((volatile uint32_t *) 0xFA4008)
#define REPLY_SCSI      ((volatile uint16_t *) 0xFA400E)
#define REPLY_OFFSET    ((volatile uint16_t *) 0xFA4010)    // where the read data starts (double buffered halves)

#define CART_REPLY_TICKS    1000                // 5 s - more than the Pico's host timeout (3 s)
#define CART_BUSY_TICKS     800                 // 4 s of BUSY (the previous command still runs) - then fail

void clearCache030(void);
uint8_t acsiNeedsCacheFlush(void);

static uint16_t tokenCounter;

// The token tells which frame the reply is for: the counter in the high word, its complement in the low word - both
// words change every time, so a torn read of the long never matches. Never the one in the block now (e.g. after reset).
static uint32_t nextToken(void)
{
    uint32_t token;

    if(tokenCounter == 0) {                     // first use - start somewhere else than the last run
        tokenCounter = (uint16_t) *HZ_200;
    }

    do {
        tokenCounter++;
        token = (((uint32_t) tokenCounter) << 16) | ((uint16_t) ~tokenCounter);
    } while(token == *REPLY_TOKEN);

    return token;
}

static inline void flushIfNeeded(void)
{
    if(acsiNeedsCacheFlush()) {
        clearCache030();
    }
}

// 1 when the reply to this token came
static uint8_t waitReply(uint32_t token)
{
    uint32_t until = *HZ_200 + CART_REPLY_TICKS;

    while(1) {
        flushIfNeeded();

        if(*REPLY_TOKEN == token) {
            return 1;
        }

        if(*HZ_200 >= until) {
            return 0;
        }
    }
}

uint8_t cartIsPresent(void)
{
    flushIfNeeded();
    return (*REPLY_SIGNATURE == PROTO_SIGNATURE) ? 1 : 0;
}

static void cartCmdLocked(uint8_t readNotWrite, uint8_t *cmd, uint8_t cmdLength, uint8_t *buffer, uint16_t sectorCount);

void cart_cmd(uint8_t readNotWrite, uint8_t *cmd, uint8_t cmdLength, uint8_t *buffer, uint16_t sectorCount)
{
    hdIf.success        = FALSE;
    hdIf.statusByte     = ACSIERROR;
    hdIf.phaseChanged   = FALSE;

    // Set FLOCK for the whole command, then put the old value back. No waiting for it to be free (acsi_cmd waits,
    // as the DMA chip is shared with the floppy - the cartridge doesn't use the DMA chip): at boot TOS may still hold
    // it (CE_DD started by the cartridge before the disk boot didn't find the device when this waited).
    uint16_t oldFlock = *FLOCK;
    *FLOCK = -1;

    cartCmdLocked(readNotWrite, cmd, cmdLength, buffer, sectorCount);

    *FLOCK = oldFlock;
}

static void cartCmdLocked(uint8_t readNotWrite, uint8_t *cmd, uint8_t cmdLength, uint8_t *buffer, uint16_t sectorCount)
{
    uint16_t hdr[8];                            // CE header: CDB length, CDB (14 B)
    uint8_t *hdrBytes = (uint8_t *) hdr;
    uint32_t total = ((uint32_t) sectorCount) * 512;
    uint32_t done = 0;                          // read: bytes copied, write: bytes sent
    uint32_t token;
    uint16_t status, length;
    int i;

    if(cmdLength > 14) {
        return;
    }

    hdr[0] = cmdLength;
    for(i=0; i<14; i++) {
        hdrBytes[2 + i] = (i < cmdLength) ? cmd[i] : 0;
    }

    // send the command - again while the Pico says BUSY (its previous command still runs, e.g. after our timeout);
    // not when called from an interrupt (forceFlock) - fail at once there, it would block the interrupted code
    uint32_t busyUntil = *HZ_200 + (hdIf.forceFlock ? 0 : CART_BUSY_TICKS);
    uint32_t firstPart = readNotWrite ? 0 : ((total < PROTO_CE_WRITE_MAX) ? total : PROTO_CE_WRITE_MAX);

    while(1) {
        token = nextToken();
        cartSendFrame(PROTO_CMD_CE, token, hdrBytes, 16, buffer, firstPart);

        if(!waitReply(token)) {
            return;                             // no reply - fail
        }

        if(*REPLY_STATUS != PROTO_ST_BUSY) {
            break;
        }

        if(*HZ_200 >= busyUntil) {
            return;
        }

        uint32_t pause = *HZ_200 + 10;          // 50 ms
        while(*HZ_200 < pause);
    }

    done = firstPart;

    while(1) {
        status = *REPLY_STATUS;
        length = *REPLY_LENGTH;

        switch(status) {
            case PROTO_ST_OK:                   // done - the last part of the read data, the status byte
                if(readNotWrite && done < total) {
                    uint32_t cnt = ((total - done) < length) ? (total - done) : length;
                    cartCopyIn(buffer + done, *REPLY_OFFSET, cnt);
                }
                hdIf.statusByte = (uint8_t) *REPLY_SCSI;
                hdIf.success    = TRUE;
                return;

            case PROTO_ST_MORE:                 // a full reply area of read data, more comes after CONTINUE
                if(!readNotWrite) {
                    return;
                }
                if(done < total) {
                    uint32_t cnt = ((total - done) < length) ? (total - done) : length;
                    cartCopyIn(buffer + done, *REPLY_OFFSET, cnt);
                    done += cnt;
                }
                token = nextToken();
                cartSendFrame(PROTO_CMD_CE_CONTINUE, token, 0, 0, 0, 0);
                break;

            case PROTO_ST_NEED_DATA: {          // the host wants more write data - the next part (0 B: no more)
                if(readNotWrite) {
                    return;
                }
                uint32_t cnt = total - done;
                if(cnt > PROTO_DATA_MAX) {
                    cnt = PROTO_DATA_MAX;
                }
                token = nextToken();
                cartSendFrame(PROTO_CMD_CE_DATA, token, 0, 0, buffer + done, cnt);
                done += cnt;
                break;
            }

            default:                            // not connected, no device, host timeout, ... - fail
                return;
        }

        if(!waitReply(token)) {
            return;
        }
    }
}
