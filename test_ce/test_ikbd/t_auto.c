// test_ikbd: tests without user input - commands and status inquiries of the IKBD protocol (Atari, 02/26/1985).
// Nothing may be touched while they run (keys, mouse, joystick) - the replies are recorded as exact values.
// A mouse in port 0 is read as a joystick after any joystick command: its lines are wherever the mouse stopped,
// so the joystick 0 bits are recorded as fuzzy.
#include <mint/osbind.h>

#include "../common/helpers.h"
#include "../common/rec.h"
#include "ik.h"

#define Q(key, ...)     do { static const uint8_t c_[] = {__VA_ARGS__}; query((key), c_, sizeof(c_)); } while(0)
#define SEND(...)       do { static const uint8_t c_[] = {__VA_ARGS__}; ikSend(c_, sizeof(c_)); } while(0)

static uint8_t buf[256];

// send a command which has no reply, record anything that comes anyway
static void sendNoReply(const char *key, const uint8_t *cmd, int n)
{
    ikDrain();
    ikSend(cmd, n);
    int cnt = ikRecv(buf, sizeof(buf), 150, 30);
    recBytes(key, buf, cnt);
}
#define SNR(key, ...)   do { static const uint8_t c_[] = {__VA_ARGS__}; sendNoReply((key), c_, sizeof(c_)); } while(0)

//--------------------------------------------------
static void t01_reset(void)
{
    rec_test(0x01, "RESET 80 01 - reply (F0 by the doc), latency");
    static const uint8_t cmd[2] = {0x80, 0x01};
    int i;

    for(i=0; i<3; i++) {
        ikDrain();
        ikSend(cmd, 2);
        int cnt = ikRecv(buf, sizeof(buf), 1000, 60);
        recBytes("reply", buf, cnt);
        rec_f("ms", ikFirstByteTicks * 5);
    }
}

static void t02_resetBadSecond(void)
{
    rec_test(0x02, "80 + not 01 is ignored (and the 80 too)");
    ikReset();
    SNR("80 02", 0x80, 0x02);
    Q("then 88", 0x88);

    ikReset();
    Q("80 88", 0x80, 0x88);                 // is the 88 eaten as the 2nd byte, or an inquiry?
    Q("then 88", 0x88);

    ikReset();
    Q("80 80 01", 0x80, 0x80, 0x01);        // 2nd 80 is a bad 2nd byte - then 01 alone is a NOP?
    Q("then 88", 0x88);
}

static void t03_defaults(void)
{
    rec_test(0x03, "status inquiries after RESET (defaults)");
    ikReset();
    Q("87 btn action", 0x87);
    Q("88 mouse mode", 0x88);
    Q("89 mouse mode", 0x89);
    Q("8A mouse mode", 0x8a);
    Q("8B threshold", 0x8b);
    Q("8C scale", 0x8c);
    Q("8F y origin", 0x8f);
    Q("90 y origin", 0x90);
    Q("92 mouse enable", 0x92);
    Q("94 joy mode", 0x94);
    Q("95 joy mode", 0x95);
    Q("99 joy mode", 0x99);
    Q("9A joy enable", 0x9a);
}

static void t04_undefinedInquiries(void)
{
    rec_test(0x04, "inquiries the doc doesn't list");
    static const uint8_t cmds[] = {0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x8d, 0x8e, 0x91, 0x93, 0x96, 0x97, 0x98,
                                   0x9b, 0x9c, 0x9d, 0xa0, 0xa1, 0xa2};
    unsigned i;
    char key[8];

    for(i=0; i<sizeof(cmds); i++) {
        ikReset();
        ce_snprintf(key, sizeof(key), "%02X", cmds[i]);
        query(key, &cmds[i], 1);
        Q("then 88", 0x88);                 // still talking normally?
    }
}

static void t05_nops(void)
{
    rec_test(0x05, "undefined commands should be NOPs");
    static const uint8_t cmds[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x1d, 0x1e, 0x1f, 0x23, 0x24, 0x3f,
                                   0x40, 0x7f};
    unsigned i;
    char key[16];

    ikReset();
    for(i=0; i<sizeof(cmds); i++) {
        ce_snprintf(key, sizeof(key), "%02X + 88", cmds[i]);
        uint8_t c[2] = {cmds[i], 0x88};
        query(key, c, 2);
    }
}

static void t06_buttonAction(void)
{
    rec_test(0x06, "07 SET MOUSE BUTTON ACTION -> 87");
    static const uint8_t vals[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0xff};
    unsigned i;
    char key[8];

    for(i=0; i<sizeof(vals); i++) {
        ikReset();
        uint8_t c[2] = {0x07, vals[i]};
        ikSend(c, 2);
        ce_snprintf(key, sizeof(key), "07 %02X", vals[i]);
        uint8_t q = 0x87;
        query(key, &q, 1);
    }
}

// inquiry while the IKBD floods: look for the F6 reply in what came in 0.5 s
static void queryInFlood(const char *key, uint8_t cmd, uint8_t exact)
{
    static uint8_t fb[600];
    ikSend(&cmd, 1);
    int cnt = ikCollect(fb, sizeof(fb), 500);
    if(cnt > (int) sizeof(fb)) {
        cnt = sizeof(fb);
    }
    int found = -1, i;
    for(i = 0; i + 8 <= cnt; i++) {
        if(fb[i] == 0xf6) {
            found = i;
            break;
        }
    }
    if(found < 0) {
        if(exact) rec_xs(key, "-"); else rec_fs(key, "-");
    } else {
        if(exact) recBytes(key, fb + found, 8); else recBytesF(key, fb + found, 8);
    }
}

static void t07_mouseModes(void)
{
    rec_test(0x07, "mouse modes -> 88 / 89 / 8A");

    ikReset();
    SEND(0x09, 0x01, 0x3f, 0x00, 0xc7);     // absolute, max 319 x 199
    Q("abs 88", 0x88);
    Q("abs 89", 0x89);
    Q("abs 8A", 0x8a);

    SEND(0x09, 0xff, 0xff, 0xff, 0xff);
    Q("abs FFFF 89", 0x89);
    SEND(0x09, 0x00, 0x00, 0x00, 0x00);
    Q("abs 0 89", 0x89);

    SEND(0x0a, 0x05, 0x07);                 // keycode, deltas 5, 7
    Q("key 88", 0x88);
    Q("key 8A", 0x8a);
    ikDrain();
    SEND(0x0a, 0x00, 0x00);                 // distance 0 - the real IKBD floods (or hangs) here
    int cnt = ikCollect(buf, sizeof(buf), 500);
    rec_f("key 0 bytes in 0.5 s", cnt);
    recBytesF("key 0 first", buf, cnt > 8 ? 8 : cnt);
    queryInFlood("key 0 8A", 0x8a, 0);   // real IKBD: reply mixed with the keycodes or lost
    SEND(0x08);
    ikCollect(buf, sizeof(buf), 200);

    SEND(0x08);                             // relative
    Q("rel 88", 0x88);
}

static void t08_thresholdScale(void)
{
    rec_test(0x08, "0B threshold / 0C scale -> 8B / 8C, in each mode");

    ikReset();
    SEND(0x0b, 0x05, 0x0a);
    Q("rel 0B 5 10", 0x8b);
    SEND(0x0c, 0x02, 0x03);
    Q("rel 0C 2 3", 0x8c);
    ikDrain();
    SEND(0x0b, 0x00, 0x00);                 // threshold 0 - flood?
    int cnt = ikCollect(buf, sizeof(buf), 500);
    rec_f("0B 0 0 bytes in 0.5 s", cnt);
    queryInFlood("0B 0 0 8B", 0x8b, 1);
    SEND(0x0b, 0x01, 0x01);
    ikCollect(buf, sizeof(buf), 200);
    SEND(0x0c, 0x00, 0x00);
    Q("0C 0 0", 0x8c);

    SEND(0x09, 0x01, 0x3f, 0x00, 0xc7);
    Q("abs 8B", 0x8b);                      // does the abs mode change them?
    Q("abs 8C", 0x8c);
    SEND(0x0b, 0x03, 0x04);
    Q("abs 0B 3 4", 0x8b);
    SEND(0x0c, 0x06, 0x07);
    Q("abs 0C 6 7", 0x8c);
    SEND(0x08);
    Q("back rel 8B", 0x8b);
    Q("back rel 8C", 0x8c);

    ikReset();
    Q("after reset 8B", 0x8b);
    Q("after reset 8C", 0x8c);
}

static void t09_yOrigin(void)
{
    rec_test(0x09, "0F / 10 Y origin -> 8F / 90");
    ikReset();
    SEND(0x0f);
    Q("0F 8F", 0x8f);
    Q("0F 90", 0x90);
    SEND(0x10);
    Q("10 8F", 0x8f);
    SEND(0x0f);
    ikReset();
    Q("reset 8F", 0x8f);
}

static void t0a_mouseDisable(void)
{
    rec_test(0x0a, "12 DISABLE MOUSE -> 92, mouse commands enable it again");
    ikReset();
    SEND(0x12);
    Q("12 92", 0x92);
    Q("12 88", 0x88);
    SEND(0x0b, 0x02, 0x02);                 // threshold - is that a 'mouse mode command'?
    Q("0B 92", 0x92);
    SEND(0x08);
    Q("08 92", 0x92);

    SEND(0x12);
    SEND(0x09, 0x00, 0x10, 0x00, 0x10);
    Q("09 92", 0x92);
    SEND(0x12);
    SEND(0x0a, 0x01, 0x01);
    Q("0A 92", 0x92);
    SEND(0x12);
    SEND(0x07, 0x04);                       // buttons as keys while disabled
    Q("07 92", 0x92);
}

static void t0b_joyModes(void)
{
    rec_test(0x0b, "joystick modes -> 94 / 95 / 99 / 9A");
    ikReset();
    SEND(0x15);
    Q("15 94", 0x94);
    Q("15 9A", 0x9a);
    SEND(0x19, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06);
    Q("19 94", 0x94);
    Q("19 99", 0x99);
    SEND(0x1a);
    Q("1A 9A", 0x9a);
    Q("1A 94", 0x94);
    SEND(0x14);
    Q("14 9A", 0x9a);
    Q("14 94", 0x94);
    Q("14 88", 0x88);                       // a joystick command - mouse still the mouse?
    Q("14 92", 0x92);
}

// FD j0 j1 - j0 is a mouse in the joystick port 0 -> fuzzy
static void recJoyReport(const char *key)
{
    char k[24];
    ce_snprintf(k, sizeof(k), "%s len", key);
    rec_x(k, replyLen);
    if(replyLen == 3) {
        ce_snprintf(k, sizeof(k), "%s hdr", key);
        rec_xh(k, replyBuf[0]);
        ce_snprintf(k, sizeof(k), "%s j0", key);
        rec_f(k, replyBuf[1]);
        ce_snprintf(k, sizeof(k), "%s j1", key);
        rec_xh(k, replyBuf[2]);
    }
}

static void interrogateJoy(const char *key)
{
    static const uint8_t c = 0x16;
    ikDrain();
    ikSend(&c, 1);
    replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
    recJoyReport(key);
}

static void t0c_joyInterrogate(void)
{
    rec_test(0x0c, "16 JOYSTICK INTERROGATION in each joystick mode");
    ikReset();
    interrogateJoy("reset");
    SEND(0x15);
    interrogateJoy("15");
    SEND(0x1a);
    interrogateJoy("1A");
    SEND(0x14);
    interrogateJoy("14");
    SEND(0x12);                             // mouse off - port 0 now a joystick?
    interrogateJoy("12");
}

static void t0d_joyMonitoring(void)
{
    rec_test(0x0d, "17 JOYSTICK MONITORING, rate 10 = 100 ms");
    ikReset();
    ikDrain();
    SEND(0x17, 0x0a);
    int cnt = ikCollect(buf, sizeof(buf), 1000);
    rec_f("bytes in 1 s", cnt);             // 2 bytes per sample
    if(cnt >= 2) {
        rec_xh("1st fire byte", buf[0]);
        rec_xh("1st j1 nibble", buf[1] & 0x0f);
    }

    SEND(0x17, 0x01);                       // fastest the doc allows
    cnt = ikCollect(buf, sizeof(buf), 500);
    rec_f("rate 1, bytes in 0.5 s", cnt);

    SEND(0x14);                             // out of it by another joystick mode
    ikCollect(buf, sizeof(buf), 100);       // the samples sent before it took effect
    cnt = ikCollect(buf, sizeof(buf), 300);
    rec_f("after 14, bytes", cnt);
    Q("then 94", 0x94);

    SEND(0x17, 0x0a);
    ikCollect(buf, sizeof(buf), 200);
    static const uint8_t r[2] = {0x80, 0x01};
    ikSend(r, 2);                           // out of it by RESET - the reply among the samples
    cnt = ikRecv(buf, sizeof(buf), 1000, 150);
    recBytesF("reset in monitoring", buf, cnt);
    Q("then 94", 0x94);
}

static void t0e_fireMonitoring(void)
{
    rec_test(0x0e, "18 FIRE BUTTON MONITORING");
    ikReset();
    ikDrain();
    SEND(0x18);
    int cnt = ikCollect(buf, sizeof(buf), 300);
    rec_f("bytes in 0.3 s", cnt);           // 8 samples per byte, as fast as the line goes
    int i, nonZero = 0;
    for(i=0; i<cnt && i<(int) sizeof(buf); i++) {
        if(buf[i]) nonZero++;
    }
    rec_x("non-zero bytes", nonZero);       // fire not pressed

    SEND(0x14);
    ikCollect(buf, sizeof(buf), 100);
    cnt = ikCollect(buf, sizeof(buf), 300);
    rec_f("after 14, bytes", cnt);
    Q("then 94", 0x94);
}

static void t0f_pause(void)
{
    rec_test(0x0f, "13 PAUSE OUTPUT / 11 RESUME");
    ikReset();
    SNR("13", 0x13);
    Q("13 then 88", 0x88);                  // any command resumes
    SNR("13 11", 0x13, 0x11);
    Q("then 88", 0x88);
    SNR("11 not paused", 0x11);
    Q("then 88", 0x88);
    SEND(0x13);
    interrogateJoy("13 then 16");
}

static void recClock(const char *key, uint8_t secondsExact)
{
    static const uint8_t c = 0x1c;
    char k[24];

    ikDrain();
    ikSend(&c, 1);
    replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
    if(replyLen != 7) {
        recBytes(key, replyBuf, replyLen);
        return;
    }
    recBytes(key, replyBuf, 6);             // FC YY MM DD hh mm
    ce_snprintf(k, sizeof(k), "%s ss", key);   // BCD, shown as hex
    if(secondsExact) {
        recBytes(k, replyBuf + 6, 1);
    } else {
        recBytesF(k, replyBuf + 6, 1);
    }
}

static void setClock(const uint8_t *yymmddhhmmss)
{
    uint8_t c[7];
    c[0] = 0x1b;
    memcpy(c + 1, yymmddhhmmss, 6);
    ikDrain();
    ikSend(c, 7);
    msleepInSuper(20);
}

static void t10_clock(void)
{
    rec_test(0x10, "1B / 1C time-of-day clock (BCD)");
    ikReset();

    {
        static const uint8_t c = 0x1c;
        ikDrain();
        ikSend(&c, 1);
        replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
        recBytesF("now", replyBuf, replyLen);
    }

    static const uint8_t t1[6] = {0x99, 0x12, 0x31, 0x23, 0x59, 0x58};
    setClock(t1);
    recClock("set 99-12-31 23:59:58", 0);
    msleepInSuper(2500);
    recClock("+2.5 s (year roll)", 0);

    static const uint8_t t2[6] = {0x24, 0x02, 0x28, 0x23, 0x59, 0x59};
    setClock(t2);
    msleepInSuper(1500);
    recClock("24-02-28 +1.5 s", 0);

    static const uint8_t t3[6] = {0x23, 0x02, 0x28, 0x23, 0x59, 0x59};
    setClock(t3);
    msleepInSuper(1500);
    recClock("23-02-28 +1.5 s", 0);

    static const uint8_t t4[6] = {0x86, 0x04, 0x30, 0x23, 0x59, 0x59};
    setClock(t4);
    msleepInSuper(1500);
    recClock("86-04-30 +1.5 s", 0);

    static const uint8_t t5[6] = {0x20, 0x05, 0x06, 0x07, 0x08, 0x09};
    setClock(t5);
    static const uint8_t t6[6] = {0xff, 0xff, 0xff, 0x12, 0xff, 0xff};      // only the hour - rest 'don't care'
    setClock(t6);
    recClock("FF.. hour 12", 0);
    static const uint8_t t7[6] = {0x3f, 0xf1, 0xff, 0xff, 0xff, 0xff};      // one digit of year and month
    setClock(t7);
    recClock("3F F1 digits", 0);

    static const uint8_t t8[6] = {0x25, 0x13, 0x32, 0x25, 0x60, 0x60};      // valid BCD, invalid values
    setClock(t8);
    recClock("25-13-32 25:60:60", 0);
    msleepInSuper(1500);
    recClock("+1.5 s", 0);

    static const uint8_t t9[6] = {0x20, 0x01, 0x02, 0x03, 0x04, 0x05};
    setClock(t9);
    ikReset();
    recClock("after RESET", 0);             // RESET doesn't touch the clock
}

static void t11_memRead(void)
{
    rec_test(0x11, "21 MEMORY READ - ROM (exact), RAM (fuzzy)");
    uint16_t a;
    char key[16];

    ikReset();
    for(a = 0xf000; a < 0xf030; a += 6) {
        uint8_t c[3] = {0x21, (uint8_t) (a >> 8), (uint8_t) a};
        ce_snprintf(key, sizeof(key), "%04X", a);
        query(key, c, 3);
    }
    static const uint16_t vec[] = {0xffee, 0xfff4, 0xfffa, 0xfffc};       // vectors; FFFC + 6 wraps?
    unsigned i;
    for(i=0; i<sizeof(vec)/sizeof(vec[0]); i++) {
        uint8_t c[3] = {0x21, (uint8_t) (vec[i] >> 8), (uint8_t) vec[i]};
        ce_snprintf(key, sizeof(key), "%04X", vec[i]);
        query(key, c, 3);
    }

    static const uint16_t ram[] = {0x0000, 0x0080, 0x00c0, 0x00fa};
    for(i=0; i<sizeof(ram)/sizeof(ram[0]); i++) {
        uint8_t c[3] = {0x21, (uint8_t) (ram[i] >> 8), (uint8_t) ram[i]};
        ikDrain();
        ikSend(c, 3);
        replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
        ce_snprintf(key, sizeof(key), "%04X", ram[i]);
        recBytesF(key, replyBuf, replyLen);
    }
    rec_comment("20 MEMORY LOAD / 22 CONTROLLER EXECUTE not tested - they can hang the IKBD");
}

static void t12_absPosition(void)
{
    rec_test(0x12, "absolute mouse: 0E LOAD / 0D INTERROGATE");
    ikReset();
    Q("0D in rel mode", 0x0d);

    SEND(0x09, 0x01, 0x3f, 0x00, 0xc7);     // max 319 x 199
    Q("0D after 09", 0x0d);
    SEND(0x0e, 0x00, 0x00, 0x64, 0x00, 0x32);
    Q("load 100,50", 0x0d);
    Q("again", 0x0d);
    SEND(0x0e, 0x00, 0x02, 0x00, 0x02, 0x00);
    Q("load 512,512 > max", 0x0d);
    SEND(0x0e, 0x55, 0x00, 0x0a, 0x00, 0x0b);
    Q("filler 55, 10,11", 0x0d);
    SEND(0x0e, 0x00, 0xff, 0xff, 0xff, 0xff);
    Q("load FFFF,FFFF", 0x0d);

    SEND(0x0e, 0x00, 0x00, 0x64, 0x00, 0x32);
    SEND(0x09, 0x02, 0x00, 0x02, 0x00);     // 09 again - resets the coordinates?
    Q("09 again", 0x0d);

    SEND(0x0e, 0x00, 0x00, 0x64, 0x00, 0x32);
    SEND(0x0f);                             // y origin with abs mouse
    Q("0F", 0x0d);
    SEND(0x10);
    Q("10", 0x0d);

    SEND(0x0e, 0x00, 0x00, 0x64, 0x00, 0x32);
    SEND(0x08);
    SEND(0x09, 0x01, 0x3f, 0x00, 0xc7);
    Q("08 then 09", 0x0d);
}

static void t13_restoreFromStatus(void)
{
    rec_test(0x13, "status reply sent back as commands restores the state");
    uint8_t saved[8];

    ikReset();
    SEND(0x09, 0x01, 0x3f, 0x00, 0xc7);
    Q("89", 0x89);
    if(replyLen != 8) {
        return;
    }
    memcpy(saved, replyBuf + 1, 7);         // without the F6 header
    ikReset();
    ikDrain();
    ikSend(saved, 7);
    Q("restored 89", 0x89);

    SEND(0x0b, 0x07, 0x09);
    Q("8B", 0x8b);
    memcpy(saved, replyBuf + 1, 7);
    ikReset();
    ikDrain();
    ikSend(saved, 7);
    Q("restored 8B", 0x8b);
}

static void t14_latency(void)
{
    rec_test(0x14, "reply latency (fuzzy)");
    int i;
    uint32_t sum = 0;
    ikReset();
    for(i=0; i<10; i++) {
        static const uint8_t c = 0x88;
        ikDrain();
        ikSend(&c, 1);
        ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
        sum += ikFirstByteTicks;
    }
    rec_f("88 x10 ticks", sum);
}

void autoTests(void)
{
    rec_comment("automatic tests - don't touch keyboard, mouse, joystick");
    t01_reset();
    t02_resetBadSecond();
    t03_defaults();
    t04_undefinedInquiries();
    t05_nops();
    t06_buttonAction();
    t07_mouseModes();
    t08_thresholdScale();
    t09_yOrigin();
    t0a_mouseDisable();
    t0b_joyModes();
    t0c_joyInterrogate();
    t0d_joyMonitoring();
    t0e_fireMonitoring();
    t0f_pause();
    t10_clock();
    t11_memRead();
    t12_absPosition();
    t13_restoreFromStatus();
    t14_latency();
    ikReset();
}
