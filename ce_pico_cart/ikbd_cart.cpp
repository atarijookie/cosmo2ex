#include <Ethernet.h>

#include "defs.h"
#include "utils.h"
#include "cart_bus.h"
#include "cart_protocol.h"
#include "ikbd_cart.h"

// The connection part is the one of ce_pico_hdd/ikbd.cpp, without the UARTs: nothing comes from an ST keyboard or from
// the ST (it can't write to the cartridge), so only the ALIVE marks go to the host - the host takes this as an IKBD
// device whose ST never sent a command, i.e. IKBD in its power on state (relative mouse, joystick events).

#define UARTMARK_ALIVE      0xEE        // keep in sync with ce_pico_hdd/ikbd.h

extern String hostIpString;
extern uint16_t hostPortIkbd;
extern volatile bool connected;         // HDD connection to the host
extern volatile bool ikbdConnected;
extern EthernetClient clientIkbd;

void logSockets(const char* where);

static volatile uint16_t* const block = &cartWindow[CART_WIN_ROM4][CART_IKBD_OFFSET / 2];

static uint16_t mouseX, mouseY, buttons = 0, joy0, joy1, keyCount;

// the IKBD stream parser - a packet header, then its data bytes
static uint8_t  packet[8];
static uint8_t  packetLen;              // bytes in packet[]
static uint8_t  packetNeed;             // whole length of the packet in packet[0], 0 = between packets

// Write the changed values with seq odd, then even again - the Atari reads seq before and after the data (cart_protocol.h)
static void blockPublish(void)
{
    uint16_t seq = block[CART_IKBD_W_SEQ] + 1;      // odd: changing
    block[CART_IKBD_W_SEQ] = seq;
    __dmb();

    block[CART_IKBD_W_MOUSE_X]   = mouseX;
    block[CART_IKBD_W_MOUSE_Y]   = mouseY;
    block[CART_IKBD_W_BUTTONS]   = buttons;
    block[CART_IKBD_W_JOY0]      = joy0;
    block[CART_IKBD_W_JOY1]      = joy1;
    block[CART_IKBD_W_KEY_COUNT] = keyCount;

    __dmb();
    block[CART_IKBD_W_SEQ] = seq + 1;               // even: done
}

void ikbdCartInit(void)
{
    static_assert(CART_IKBD_OFFSET >= CART_TEST_PATTERN_END, "IKBD block overlaps the test pattern");
    static_assert(CART_IKBD_OFFSET + CART_IKBD_BYTES <= PROTO_BLOCK_OFFSET, "IKBD block overlaps the reply block");

    for(int i=0; i < CART_IKBD_BYTES / 2; i++) {
        block[i] = 0;
    }

    block[CART_IKBD_W_MAGIC]     = CART_IKBD_MAGIC >> 16;
    block[CART_IKBD_W_MAGIC + 1] = CART_IKBD_MAGIC & 0xffff;
    block[CART_IKBD_W_EPOCH]     = (uint16_t) (time_us_32() ^ (time_us_32() >> 16)) | 1;     // never 0 (= no block yet)
}

// one byte of the host's IKBD stream
static void parseByte(uint8_t b)
{
    if(packetNeed == 0) {                   // between packets: a key, or a packet header
        if(b < 0xF6) {
            if((b & 0x7f) > 0x72) {         // not an ST key (e.g. $F0 - $F5 status bytes after an IKBD reset) - skip
                return;
            }
            block[CART_IKBD_W_KEYS + (keyCount % CART_IKBD_KEYS)] = b;     // the entry first, then the counter
            keyCount++;
            blockPublish();
            return;
        }

        switch(b) {                         // the packet lengths of the IKBD (header included)
            case 0xF6: packetNeed = 8; break;       // status report
            case 0xF7: packetNeed = 6; break;       // absolute mouse
            case 0xFC: packetNeed = 7; break;       // time of day
            case 0xFD: packetNeed = 3; break;       // joystick report (interrogation)
            case 0xFE:
            case 0xFF: packetNeed = 2; break;       // joystick 0 / 1 event
            default:   packetNeed = 3; break;       // $F8 - $FB relative mouse
        }
        packet[0] = b;
        packetLen = 1;
        return;
    }

    packet[packetLen++] = b;
    if(packetLen < packetNeed) {
        return;
    }
    packetNeed = 0;                         // complete

    uint8_t h = packet[0];
    if(h >= 0xF8 && h <= 0xFB) {            // relative mouse: buttons in the header, dx, dy signed
        mouseX  += (int8_t) packet[1];
        mouseY  += (int8_t) packet[2];
        buttons  = h & 3;
        blockPublish();
    } else if(h == 0xFE || h == 0xFF) {     // joystick event
        if(h == 0xFE) joy0 = packet[1]; else joy1 = packet[1];
        blockPublish();
    } else if(h == 0xFD) {                  // joystick report - both
        joy0 = packet[1];
        joy1 = packet[2];
        blockPublish();
    }
    // status, absolute mouse, time of day - only as answers to ST commands, which never come here
}

static void ikbdConnectDisconnect(void)
{
    static uint32_t lastAttempt = 0xffff0000;   // -65k

    // the socket might have been closed by the host (e.g. ce_cores restarted) - take the real state
    if(ikbdConnected && !clientIkbd.connected()) {
        debug("ikbd - connection lost\n");
        logSockets("ikbd lost");
        ikbdConnected = false;
        clientIkbd.stop();
    }

    if(!connected || hostPortIkbd == 0) {       // no host - no IKBD either
        if(ikbdConnected) {
            debug("ikbd - disconnect (hdd connection lost)\n");
            ikbdConnected = false;
            clientIkbd.stop();
        }
        return;
    }

    uint32_t now = millis();
    if(!ikbdConnected && (now - lastAttempt) >= 1000) {     // not too often, connect() blocks
        lastAttempt = now;

        clientIkbd.stop();
        ikbdConnected = clientIkbd.connect(hostIpString.c_str(), hostPortIkbd);
        debug("ikbd - connect to port %d: %d (took %u ms)\n", hostPortIkbd, ikbdConnected, millis() - now);
        packetNeed = 0;                         // a new stream
        if(!ikbdConnected) {
            logSockets("ikbd connect failed");
        }
    }
}

void ikbdCartProcess(void)
{
    static uint32_t lastRun = 0, lastAlive = 0;

    uint32_t now = millis();
    if(now - lastRun < 10) {                    // the CE_DD VBL reads it at most every 14 ms
        return;
    }
    lastRun = now;

    ikbdConnectDisconnect();

    if(!ikbdConnected) {
        return;
    }

    if(now - lastAlive >= 1000) {               // the host drops IKBD clients which don't send anything
        lastAlive = now;
        uint8_t data[2] = {UARTMARK_ALIVE, UARTMARK_ALIVE};
        clientIkbd.write(data, 2);
    }

    uint8_t bfr[64];
    int avail;
    while((avail = clientIkbd.available()) > 0) {
        int got = clientIkbd.read(bfr, MIN(avail, (int) sizeof(bfr)));
        if(got <= 0) {
            break;
        }
        for(int i=0; i<got; i++) {
            parseByte(bfr[i]);
        }
    }
}
