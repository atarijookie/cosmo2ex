#include <Arduino.h>

#include "hardware/sync.h"

#include "defs.h"
#include "utils.h"
#include "cart_bus.h"
#include "cart_protocol.h"
#include "ipc.h"
#include "boot_status.h"
#include "sting_net.h"

// See cart_protocol.h for the protocol. The addresses come from cartAddrRing (every bus cycle, logged by DMA), so a
// late core 1 doesn't lose words - unless it's late by more than the ring (~2 ms of back to back bus cycles).

extern uint16_t version[2];
extern volatile bool connected;

// PROTO_CMD_CE in progress - core 1 only
enum { CE_WAIT_NONE = 0, CE_WAIT_READ, CE_WAIT_DATA };     // waiting for the Atari: CONTINUE / DATA

static struct {
    bool     busy;
    uint8_t  waiting;               // CE_WAIT_*
    uint32_t token;                 // of the last frame of this command - the next reply is for it
    uint32_t lastActivity;          // millis() of the last event (host message, frame, data sent)
    uint8_t  fillHalf;              // read data: the half being filled from the host (0 / 1)
    uint8_t  giveHalf;              // read data: the half the Atari gets next
    uint32_t halfFill[2];           // read data bytes in each half
    bool     halfFull[2];           // the half is full - till the Atari copied it (CONTINUE)
    bool     statusPending;         // the host's status came - the reply goes out once all the halves are copied
    uint8_t  statusByte;
    uint32_t readTotal;             // for the log
    uint32_t writeBase;             // offset of the write data in the data area: after the CE header, or 0 (CE_DATA)
    uint32_t writeAvail;            // write data bytes from the Atari in the data area now
    uint32_t writeUsed;             // of them sent to the host
    uint32_t writeTotal;            // for the log
    bool     writeNoMore;           // the Atari has no more write data (CE_DATA with 0 words) - zeros from now on
    uint32_t writeRequest;          // the rest of the current DATA_WRITE request of the host
    bool     writeHeaderPending;    // the ATN_WRITE_MORE_DATA header of the request not sent yet
    uint32_t start;                 // millis() of the start - for the log
    uint32_t hostMessages;          // for the log
    uint32_t waitStart;             // millis() when MORE / NEED_DATA was sent - for the log
    uint32_t atariMs;               // time spent waiting for the Atari (CONTINUE / DATA) - for the log
    uint32_t parts;                 // MORE / NEED_DATA count - for the log
    uint32_t lastHostMsg;           // millis() of the last host message - for the log
    uint32_t maxHostGap;            // the longest wait for the host while not waiting for the Atari - for the log
    bool     quiet;                 // not logged (STinG's raw network commands)
} ce;

static IPCbuffer* pendingBfr = NULL;    // host message being handled - the read data may not fit the reply area at once
static uint32_t   pendingOff;

enum {
    PS_MAGIC1 = 0,
    PS_MAGIC2,
    PS_CMD,
    PS_TOKEN_HI,
    PS_TOKEN_LO,
    PS_COUNT,
    PS_PAYLOAD,
    PS_CHECKSUM
};

static uint32_t ringReadPos;
static uint32_t rom3Base;               // RAM address of the ROM3 window - its entries in the ring are the command words

static uint8_t  state = PS_MAGIC1;
static uint32_t lastWordUs;
static uint16_t frameCmd;
static uint32_t frameToken;
static uint16_t frameCount;             // payload words announced
static uint16_t frameGot;               // payload words received
static uint16_t frameSum;

#define DATA_MAX_WORDS  (PROTO_DATA_MAX / 2)

static uint16_t* const block = &cartWindow[CART_WIN_ROM4][PROTO_BLOCK_OFFSET / 2];
static uint16_t* const data  = &cartWindow[CART_WIN_ROM4][PROTO_DATA_OFFSET / 2];

static struct {
    uint32_t framesOk;
    uint32_t badChecksum;
    uint32_t tooLong;
    uint32_t dropped;               // frames that stopped half way (restart timeout)
    uint32_t ringNearlyFull;        // the reader was > 3/4 of the ring behind - words may get lost
    uint32_t rom3Words;
    uint32_t rom3OddWords;          // odd command words - /UDS H reads; 0 here while sending odd words = bit 0 gets lost
    uint32_t lateSlots;             // ring slot not written yet when the reader got to it (read again later)
} stats, statsLogged;

void cartProtocolInit(void)
{
    rom3Base = cartWindowBase(CART_WIN_ROM3);
    ringReadPos = cartAddrRingWritePos();

    memset(block, 0, PROTO_DATA_OFFSET - PROTO_BLOCK_OFFSET);
    block[4] = PROTO_SIGNATURE >> 16;
    block[5] = PROTO_SIGNATURE & 0xffff;
    block[6] = PROTO_VERSION;

    debug("cartProtocolInit: reply block at ROM4 +%04X, data at +%04X (max %u B)\n", PROTO_BLOCK_OFFSET, PROTO_DATA_OFFSET, PROTO_DATA_MAX);
}

// status + length, then the token - low word first: a reader that sees the new high word sees the new low word too
static void __not_in_flash_func(reply)(uint32_t token, uint16_t status, uint16_t length, uint16_t dataOffset = 0)
{
    block[2] = status;
    block[3] = length;
    block[8] = dataOffset;
    __dmb();
    block[1] = token & 0xffff;
    __dmb();
    block[0] = token >> 16;
    __dmb();
}

// Atari byte k of the data area: the words are in Atari order (bits 15..8 = the even byte), the RAM little endian
static inline uint8_t dataByteGet(uint32_t k)
{
    return ((uint8_t*) data)[k ^ 1];
}

static inline void dataBytePut(uint32_t k, uint8_t b)
{
    ((uint8_t*) data)[k ^ 1] = b;
}

static void releasePending(void)
{
    if(pendingBfr) {
        ipcReleaseBuffer(pendingBfr);
        pendingBfr = NULL;
    }
}

// the end of the command - status byte from the host, or an error
static void ceReply(uint16_t protoStatus, uint8_t scsiStatus)
{
    if(!ce.quiet)
    debug("cart CE end: status %d, scsi %02X, read %u B, wrote %u B, %u host messages, %u ms (%u parts, Atari %u ms, max host gap %u ms)\n",
          protoStatus, scsiStatus, ce.readTotal, ce.writeTotal, ce.hostMessages, millis() - ce.start, ce.parts, ce.atariMs,
          ce.maxHostGap);

    block[7] = scsiStatus;
    if(protoStatus == PROTO_ST_OK) {    // the last part of the read data - in the half being filled
        reply(ce.token, protoStatus, ce.halfFill[ce.fillHalf], ce.fillHalf * PROTO_HALF);
    } else {
        reply(ce.token, protoStatus, 0);
    }
    ce.busy = false;
    ce.waiting = CE_WAIT_NONE;
    releasePending();
}

static void ceDrop(const char* why)
{
    debug("cart CE dropped: %s\n", why);
    ce.busy = false;
    ce.waiting = CE_WAIT_NONE;
    releasePending();
}

// PROTO_CMD_CE frame complete (checksum ok) - pass the CDB to the host through core 0, as the ACSI bridge does
static void ceStart(void)
{
    if(ce.busy) {
        if(ce.waiting != CE_WAIT_NONE) {    // the Atari gave up on the previous one (it doesn't continue it) - drop it
            ceDrop("new command while waiting for the Atari");
        } else {                            // the host still works on the previous one - the Atari tries again later
            reply(frameToken, PROTO_ST_BUSY, 0);
            return;
        }
    }

    ce.token = frameToken;
    block[7] = 0;

    uint32_t cdbLen = data[0];
    if(frameCount < PROTO_CE_HEADER_WORDS || cdbLen < 6 || cdbLen > 14) {
        reply(frameToken, PROTO_ST_BAD_CDB, 0);
        return;
    }

    uint8_t cdb[14];
    for(uint32_t i=0; i<14; i++) {
        cdb[i] = dataByteGet(2 + i);
    }

    // The raw network commands of STinG / MiNTnet (CE_ETH.STX, CE_ETH.XIF) are answered by the Pico itself (sting_net.cpp
    // on core 0) - they work without the host too. Everything else needs the host.
    bool icd = (cdb[0] & 0x1f) == 0x1f;
    const uint8_t* p = icd ? cdb + 1 : cdb;
    bool rawNet = (p[0] & 0x1f) == 0 && p[1] == 'C' && p[2] == 'E' && (p[3] & 0x7f) == HOSTMOD_RAW_NET;

    if(!connected && !rawNet) {
        reply(frameToken, PROTO_ST_NOT_CONNECTED, 0);
        return;
    }

    // No ID check - the cartridge is one device, the host (HDD_IF_CART) takes any ID in cdb[0] as the CE device's one.

    IPCbuffer* bfr = ipcGetFreeBuffer(0, CMD_TIMEOUT_SHORT);
    if(!bfr) {
        debug("ceStart - no free IPC buffer\n");
        reply(frameToken, PROTO_ST_BUSY, 0);
        return;
    }

    memset(&ce, 0, sizeof(ce));
    ce.busy = true;
    ce.token = frameToken;
    ce.lastActivity = millis();
    ce.start = ce.lastActivity;
    ce.lastHostMsg = ce.lastActivity;
    ce.quiet = rawNet;
    ce.writeBase = 2 * PROTO_CE_HEADER_WORDS;
    ce.writeAvail = (frameCount - PROTO_CE_HEADER_WORDS) * 2;

    if(!rawNet)                         // the raw network ones come often (polling) - not logged
    debug("cart CE start: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X (%u B), write data %u B\n", cdb[0], cdb[1], cdb[2],
          cdb[3], cdb[4], cdb[5], cdb[6], cdb[7], cdb[8], cdb[9], cdbLen, ce.writeAvail);

    ipcSetBufferAndPutToFifo(bfr, 0, STATE_GET_COMMAND, cdbLen, cdb, cdbLen);
}

// Read data: give the Atari the next full half (MORE), or - when the host's status came and all the full halves are
// copied - the final reply with the rest. Only when the Atari isn't busy with a half (it answers each reply with
// CONTINUE, the next reply needs its token).
static void ceReadPump(void)
{
    if(!ce.busy || ce.waiting != CE_WAIT_NONE) {
        return;
    }

    uint8_t h = ce.giveHalf;

    if(ce.halfFull[h]) {
        reply(ce.token, PROTO_ST_MORE, PROTO_HALF, h * PROTO_HALF);
        ce.waiting = CE_WAIT_READ;
        ce.waitStart = millis();
        ce.parts++;
        return;
    }

    if(ce.statusPending) {          // all the full halves are copied - the rest is in the half being filled (== h)
        ceReply(PROTO_ST_OK, ce.statusByte);
    }
}

// PROTO_CMD_CE_CONTINUE: the Atari copied the half it got - it's free again
static void ceContinue(void)
{
    if(!ce.busy || ce.waiting != CE_WAIT_READ) {
        reply(frameToken, PROTO_ST_BAD_SEQUENCE, 0);
        return;
    }

    uint8_t h = ce.giveHalf;
    ce.halfFull[h] = false;
    ce.halfFill[h] = 0;
    ce.giveHalf = h ^ 1;

    ce.token = frameToken;
    ce.waiting = CE_WAIT_NONE;
    ce.lastActivity = millis();
    ce.atariMs += ce.lastActivity - ce.waitStart;

    ceReadPump();                   // the other half may be full already
}

// PROTO_CMD_CE_DATA: the next part of the write data is in the data area (from offset 0)
static void ceData(void)
{
    if(!ce.busy || ce.waiting != CE_WAIT_DATA) {
        reply(frameToken, PROTO_ST_BAD_SEQUENCE, 0);
        return;
    }

    ce.token = frameToken;
    ce.writeBase = 0;
    ce.writeAvail = frameCount * 2;
    ce.writeUsed = 0;
    ce.writeNoMore = (frameCount == 0);
    ce.waiting = CE_WAIT_NONE;
    ce.lastActivity = millis();
    ce.atariMs += ce.lastActivity - ce.waitStart;
    ce.lastHostMsg = ce.lastActivity;
}

// Returns true when the message is handled completely (the buffer can go back).
static bool ceHostMessage(IPCbuffer* bfr)
{
    switch(bfr->command) {
        case STATE_DATA_READ: {     // a part of the read data - into the half being filled
            uint32_t len = bfr->length;

            while(pendingOff < len) {
                uint8_t h = ce.fillHalf;

                if(ce.halfFull[h]) {        // both halves full (the Atari copies one, the other waits) - later
                    return false;
                }

                uint32_t cnt = MIN(len - pendingOff, PROTO_HALF - ce.halfFill[h]);
                uint32_t base = h * PROTO_HALF + ce.halfFill[h];
                for(uint32_t i=0; i<cnt; i++) {
                    dataBytePut(base + i, bfr->data[pendingOff + i]);
                }
                pendingOff += cnt;
                ce.halfFill[h] += cnt;
                ce.readTotal += cnt;
                ce.lastActivity = millis();

                if(ce.halfFill[h] == PROTO_HALF) {      // full - fill the other one, the Atari gets this one
                    ce.halfFull[h] = true;
                    ce.fillHalf = h ^ 1;
                    ceReadPump();
                }
            }
            return true;
        }

        case STATE_READ_STATUS:     // the end of the command - the reply once all the full halves are copied
            ce.statusPending = true;
            ce.statusByte = bfr->data[0];
            ceReadPump();
            return true;

        case STATE_DATA_WRITE:      // the host wants write data - sent by cartProtocolCeProcess()
            ce.writeRequest = bfr->length;
            ce.writeHeaderPending = true;
            return true;

        default:                    // SLM printer (PIO read / write, paced write) - not on the cartridge
            debug("cart: host message %d not supported\n", bfr->command);
            ceReply(PROTO_ST_HOST_TIMEOUT, 0);
            return true;
    }
}

void cartProtocolHostPoll(void)
{
    if(ce.busy && ce.waiting == CE_WAIT_DATA) {     // the Atari has to send the write data first
        return;
    }

    if(!pendingBfr) {
        pendingBfr = ipcGetBufferFromFifo(1);
        pendingOff = 0;

        if(!pendingBfr) {
            return;
        }

        if(!ce.busy) {              // late answer to a command that timed out / got dropped - nobody waits for it
            debug("cart: host message %d without a command\n", pendingBfr->command);
            releasePending();
            return;
        }

        ce.hostMessages++;

        uint32_t now = millis();
        if(now - ce.lastHostMsg > ce.maxHostGap) {
            ce.maxHostGap = now - ce.lastHostMsg;
        }
        ce.lastHostMsg = now;
        ce.lastActivity = now;
    }

    IPCbuffer* bfr = pendingBfr;
    if(ceHostMessage(bfr) && pendingBfr == bfr) {   // done with it (ceReply() may have released it already)
        releasePending();
    }
}

bool cartProtocolCeBusy(void)
{
    return ce.busy;
}

// Non blocking, so cartProtocolPoll() keeps emptying the address ring meanwhile (the Atari polls the reply - every poll
// is a ring entry).
void cartProtocolCeProcess(void)
{
    if(!ce.busy) {
        return;
    }

    uint32_t now = millis();

    if(ce.waiting != CE_WAIT_NONE) {
        if((now - ce.waitStart) > CE_ATARI_TIMEOUT_MS) {
            ceDrop("the Atari didn't continue");
        }
        return;
    }

    if(ce.writeHeaderPending) {
        IPCbuffer* bfr = ipcGetFreeBuffer(0, 0);
        if(!bfr) {
            return;
        }
        ipcSetBufferAndPutToFifo(bfr, 0, STATE_SEND_WRITE_MORE_DATA, ce.writeRequest, NULL, 0);
        ce.writeHeaderPending = false;
    }

    for(int parts=0; parts<4 && ce.writeRequest > 0; parts++) {
        if(ce.writeUsed >= ce.writeAvail && !ce.writeNoMore) {      // all the Atari's data used - ask for more
            reply(ce.token, PROTO_ST_NEED_DATA, MIN(ce.writeRequest, (uint32_t) 0xffff));
            ce.waiting = CE_WAIT_DATA;
            ce.lastActivity = now;
            ce.waitStart = now;
            ce.parts++;
            return;
        }

        IPCbuffer* bfr = ipcGetFreeBuffer(0, 0);
        if(!bfr) {
            break;
        }

        uint32_t cnt = MIN(ce.writeRequest, (uint32_t) IPC_BUFFER_SIZE);
        if(!ce.writeNoMore) {
            cnt = MIN(cnt, ce.writeAvail - ce.writeUsed);           // not past this part
        }

        for(uint32_t i=0; i<cnt; i++) {     // after the Atari's last part: zeros (the host gets the count it asked for)
            uint32_t k = ce.writeUsed + i;
            bfr->data[i] = (k < ce.writeAvail) ? dataByteGet(ce.writeBase + k) : 0;
        }

        ipcSetBufferAndPutToFifo(bfr, 0, STATE_DATA_WRITE, cnt, NULL, 0);
        ce.writeUsed += cnt;
        ce.writeTotal += cnt;
        ce.writeRequest -= cnt;
        ce.lastActivity = now;
    }

    if((now - ce.lastActivity) > CE_HOST_TIMEOUT_MS) {
        debug("cart: host timeout\n");
        ceReply(PROTO_ST_HOST_TIMEOUT, 0);
    }
}

static void storeLong(uint16_t* dst, uint32_t val)
{
    dst[0] = val >> 16;
    dst[1] = val & 0xffff;
}

static void handleFrame(void)
{
    if(frameCount > DATA_MAX_WORDS) {
        stats.tooLong++;
        reply(frameToken, PROTO_ST_TOO_LONG, 0);
        return;
    }

    if(frameSum != 0) {     // frameSum ends as (sum of the words) - (checksum word)
        stats.badChecksum++;
        reply(frameToken, PROTO_ST_BAD_CHECKSUM, 0);
        return;
    }

    stats.framesOk++;

    switch(frameCmd) {
        case PROTO_CMD_NOP:
            reply(frameToken, PROTO_ST_OK, 0);
            break;

        case PROTO_CMD_ECHO:        // the payload is in the data area already
            reply(frameToken, PROTO_ST_OK, frameCount * 2);
            break;

        case PROTO_CMD_INFO:
            storeLong(data +  0, stats.framesOk);
            storeLong(data +  2, stats.badChecksum);
            storeLong(data +  4, stats.tooLong);
            storeLong(data +  6, stats.dropped);
            storeLong(data +  8, stats.ringNearlyFull);
            storeLong(data + 10, stats.rom3Words);
            storeLong(data + 12, stats.rom3OddWords);
            storeLong(data + 14, stats.lateSlots);
            storeLong(data + 16, ((uint32_t) version[0] << 16) | version[1]);
            reply(frameToken, PROTO_ST_OK, PROTO_INFO_LONGS * 4);
            break;

        case PROTO_CMD_CE:          // the reply comes later - when the host sends the status
            ceStart();
            break;

        case PROTO_CMD_CE_CONTINUE:
            ceContinue();
            break;

        case PROTO_CMD_CE_DATA:
            ceData();
            break;

        case PROTO_CMD_BOOT_STATUS: {
            uint8_t ownIp[4], hostIp[4];
            uint8_t code = bootStatusGet(ownIp, hostIp);
            if(connected) {
                code = BOOTST_CONNECTED;
            }
            data[0] = code;
            data[1] = (ownIp[0] << 8) | ownIp[1];
            data[2] = (ownIp[2] << 8) | ownIp[3];
            data[3] = (hostIp[0] << 8) | hostIp[1];
            data[4] = (hostIp[2] << 8) | hostIp[3];
            reply(frameToken, PROTO_ST_OK, 10);
            break;
        }

        case PROTO_CMD_STATS_CLEAR:
            memset(&stats, 0, sizeof(stats));
            reply(frameToken, PROTO_ST_OK, 0);
            break;

        default:
            reply(frameToken, PROTO_ST_UNKNOWN_CMD, 0);
            break;
    }
}

static void __not_in_flash_func(parseWord)(uint16_t w)
{
    uint32_t now = time_us_32();

    if(state != PS_MAGIC1 && (now - lastWordUs) > PROTO_RESTART_US) {     // the rest of a frame never came
        stats.dropped++;
        state = PS_MAGIC1;
    }
    lastWordUs = now;

    switch(state) {
        case PS_MAGIC1:
            if(w == PROTO_MAGIC1) {
                state = PS_MAGIC2;
            }
            break;

        case PS_MAGIC2:
            state = (w == PROTO_MAGIC2) ? PS_CMD : ((w == PROTO_MAGIC1) ? PS_MAGIC2 : PS_MAGIC1);
            break;

        case PS_CMD:
            frameCmd = w;
            frameSum = w;
            state = PS_TOKEN_HI;
            break;

        case PS_TOKEN_HI:
            frameToken = ((uint32_t) w) << 16;
            frameSum += w;
            state = PS_TOKEN_LO;
            break;

        case PS_TOKEN_LO:
            frameToken |= w;
            frameSum += w;
            state = PS_COUNT;
            break;

        case PS_COUNT:
            frameCount = w;
            frameGot = 0;
            frameSum += w;
            state = (w == 0) ? PS_CHECKSUM : PS_PAYLOAD;
            break;

        case PS_PAYLOAD:
            if(frameGot < DATA_MAX_WORDS) {
                data[frameGot] = w;
            }
            frameGot++;
            frameSum += w;
            if(frameGot == frameCount) {
                state = PS_CHECKSUM;
            }
            break;

        case PS_CHECKSUM:
            frameSum -= w;
            state = PS_MAGIC1;
            handleFrame();
            break;
    }
}

void __not_in_flash_func(cartProtocolPoll)(void)
{
    uint32_t writePos = cartAddrRingWritePos();

    if(((writePos - ringReadPos) & (CART_ADDR_RING_ENTRIES - 1)) > (CART_ADDR_RING_ENTRIES * 3 / 4)) {
        stats.ringNearlyFull++;
    }

    // The DMA's write address moves on when the write is issued, the data lands a bit later - a slot can still hold the
    // value of the last lap. So each slot is cleared after reading (a served address is never 0), and a 0 means: not
    // written yet, try again on the next call.
    while(ringReadPos != writePos) {
        uint32_t addr = cartAddrRing[ringReadPos];

        if(addr == 0) {
            stats.lateSlots++;
            break;
        }

        cartAddrRing[ringReadPos] = 0;
        ringReadPos = (ringReadPos + 1) & (CART_ADDR_RING_ENTRIES - 1);

        if((addr & 0xffff0000) != rom3Base) {       // ROM4 - code, polls, reply reads
            continue;
        }

        uint16_t w = addr & 0xffff;
        stats.rom3Words++;
        if(w & 1) {
            stats.rom3OddWords++;
        }

        parseWord(w);
    }
}

void cartProtocolLogStats(void)
{
    if(memcmp(&stats, &statsLogged, sizeof(stats)) == 0) {
        return;
    }
    statsLogged = stats;

    debug("proto: ok %u, bad checksum %u, too long %u, dropped %u, ring nearly full %u, ROM3 words %u (odd %u), late slots %u\n",
          stats.framesOk, stats.badChecksum, stats.tooLong, stats.dropped, stats.ringNearlyFull, stats.rom3Words, stats.rom3OddWords,
          stats.lateSlots);
}
