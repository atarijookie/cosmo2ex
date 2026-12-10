// test_ikbd: IKBD access by polling the keyboard ACIA, and recording helpers - see ik.h
#include <mint/osbind.h>

#include "../common/helpers.h"
#include "../common/rec.h"
#include "../common/VT52.h"
#include "ik.h"

#define ACIA_CTRL   ((volatile uint8_t *) 0xfffffc00)
#define ACIA_DATA   ((volatile uint8_t *) 0xfffffc02)
#define MFP_IMRB    ((volatile uint8_t *) 0xfffffa15)

#define ACIA_RDRF   0x01        // a byte came
#define ACIA_TDRE   0x02        // can send

uint32_t ikFirstByteTicks;
uint8_t  replyBuf[64];
int      replyLen;

uint32_t msToTicks(int ms)
{
    return (uint32_t) ((ms + 4) / 5) + 1;      // 200 Hz ticks, +1 for the tick that's already running
}

void ikIrqOff(void)
{
    *MFP_IMRB &= ~(1 << 6);         // keyboard / MIDI ACIA interrupt off
    ikDrain();
}

void ikIrqOn(void)
{
    ikDrain();
    *MFP_IMRB |= (1 << 6);
}

static uint8_t ikGetc(uint8_t *b, uint32_t until)
{
    while(1) {
        if(*ACIA_CTRL & ACIA_RDRF) {
            *b = *ACIA_DATA;
            return 1;
        }
        if(getTicks() >= until) {
            return 0;
        }
    }
}

uint8_t ikSend(const uint8_t *b, int n)
{
    int i;
    for(i=0; i<n; i++) {
        uint32_t until = getTicks() + 200;      // 1 s
        while(!(*ACIA_CTRL & ACIA_TDRE)) {
            if(getTicks() >= until) {
                return 0;
            }
        }
        *ACIA_DATA = b[i];
    }
    return 1;
}

int ikRecv(uint8_t *buf, int max, int firstMs, int gapMs)
{
    uint32_t start = getTicks();
    uint8_t  b;
    int      cnt = 0;

    ikFirstByteTicks = 0;
    if(!ikGetc(&b, start + msToTicks(firstMs))) {
        return 0;
    }
    ikFirstByteTicks = getTicks() - start;

    uint32_t hardEnd = getTicks() + msToTicks(2000);    // the IKBD may never go quiet (e.g. keycode mouse, delta 0)
    do {
        if(cnt < max) {
            buf[cnt] = b;
        }
        cnt++;
        if(getTicks() >= hardEnd) {
            break;
        }
    } while(ikGetc(&b, getTicks() + msToTicks(gapMs)));

    return cnt;
}

int ikCollect(uint8_t *buf, int max, int ms)
{
    uint32_t until = getTicks() + msToTicks(ms);
    uint8_t  b;
    int      cnt = 0;

    while(ikGetc(&b, until)) {
        if(cnt < max) {
            buf[cnt] = b;
        }
        cnt++;
    }
    return cnt;
}

void ikDrain(void)                     // at most 1 s - in monitoring modes the IKBD never goes quiet
{
    uint8_t  b;
    uint32_t end = getTicks() + 200;

    while(ikGetc(&b, getTicks() + msToTicks(40))) {
        if(getTicks() >= end) {
            break;
        }
    }
}

int ikReset(void)
{
    static const uint8_t cmd[2] = {0x80, 0x01};
    uint8_t reply[16];

    ikDrain();
    ikSend(cmd, 2);
    return ikRecv(reply, sizeof(reply), 1000, 60);
}

static int pktLen(uint8_t h)
{
    if(h == 0xf6) return 8;                         // status report
    if(h == 0xf7) return 6;                         // absolute mouse
    if(h >= 0xf8 && h <= 0xfb) return 3;            // relative mouse
    if(h == 0xfc) return 7;                         // time of day
    if(h == 0xfd) return 3;                         // joystick report
    if(h >= 0xfe) return 2;                         // joystick event
    return 1;                                       // key make / break
}

int ikPacket(uint8_t *p, int waitMs)
{
    if(!ikGetc(&p[0], getTicks() + msToTicks(waitMs))) {
        return 0;
    }

    int len = pktLen(p[0]);
    int i;
    for(i=1; i<len; i++) {
        if(!ikGetc(&p[i], getTicks() + msToTicks(50))) {
            return i;
        }
    }
    return len;
}

//--------------------------------------------------
static void hexStr(char *out, int outSize, const uint8_t *b, int n)
{
    static const char hex[] = "0123456789ABCDEF";
    int i, o = 0;

    if(n <= 0) {
        strcpy(out, "-");
        return;
    }

    for(i=0; i<n && o < outSize - 8; i++) {
        if(i) out[o++] = ' ';
        out[o++] = hex[b[i] >> 4];
        out[o++] = hex[b[i] & 15];
    }
    if(i < n) {                                     // didn't fit - how many there were
        o += ce_snprintf(out + o, outSize - o, " +%d", n - i);
    }
    out[o] = 0;
}

void recBytes(const char *key, const uint8_t *b, int n)
{
    char s[90];
    hexStr(s, 86, b, n > 64 ? 64 : n);              // rec_str() takes ~90 chars - up to 26 bytes
    rec_xs(key, s);
    if(n > 26) {
        rec_x("count", n);
    }
}

void recBytesF(const char *key, const uint8_t *b, int n)
{
    char s[90];
    hexStr(s, 86, b, n > 64 ? 64 : n);
    rec_fs(key, s);
}

void query(const char *key, const uint8_t *cmd, int n)
{
    ikDrain();
    if(!ikSend(cmd, n)) {
        rec_xs(key, "send failed");
        replyLen = 0;
        return;
    }
    replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
    recBytes(key, replyBuf, replyLen);
}

//--------------------------------------------------
void prompt(const char *text)                       // in the flow of the log lines - fits 40 columns (ST low)
{
    if(!text[0]) {
        return;
    }
    VT52_Rev_on();
    (void) Cconws(text);
    VT52_Rev_off();
    (void) Cconws("\r\n");
}

uint8_t waitSpace(const char *text)
{
    uint8_t p[8];
    uint32_t until = getTicks() + 200 * 60;         // a minute, then it's a skip

    prompt(text);
    while(getTicks() < until) {
        int len = ikPacket(p, 100);
        if(len == 1 && p[0] == 0x39) {              // SPACE make
            ikDrain();                              // its break, anything else
            return 1;
        }
        if(len == 1 && p[0] == 0x01) {              // ESC make
            ikDrain();
            return 0;
        }
    }
    return 0;
}
