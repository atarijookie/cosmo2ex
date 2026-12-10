// test_ikbd: tests where the user presses keys, moves the mouse, uses a joystick in port 1. Each step says what to
// do; SPACE ends a step (ESC skips it). What the IKBD sent is recorded: codes and directions exact, amounts fuzzy.
#include <mint/osbind.h>

#include "../common/helpers.h"
#include "../common/rec.h"
#include "ik.h"

#define SEND(...)       do { static const uint8_t c_[] = {__VA_ARGS__}; ikSend(c_, sizeof(c_)); } while(0)

static uint8_t buf[256];

//--------------------------------------------------
// keys: everything that isn't a mouse / joystick / status packet, until SPACE (its make and break are left out)
static void keySequence(const char *key, const char *text)
{
    uint8_t p[8];
    int     n = 0;
    uint32_t until;

    prompt(text);
    until = getTicks() + 200 * 60;
    while(getTicks() < until) {
        int len = ikPacket(p, 100);
        if(len != 1) {                      // mouse packets etc. - not keys
            continue;
        }
        if(p[0] == 0x39) {                  // SPACE - done
            ikDrain();
            recBytes(key, buf, n);
            return;
        }
        if(p[0] == 0x01 && n == 0) {        // ESC as the first key - skip
            ikDrain();
            rec_xs(key, "skipped");
            return;
        }
        if(n < (int) sizeof(buf)) {
            buf[n++] = p[0];
        }
    }
    rec_xs(key, "time out");
}

static void u40_keys(void)
{
    rec_test(0x40, "keyboard make / break codes");
    ikReset();
    keySequence("A", "Press + release A, then SPACE");
    keySequence("L shift", "Press + release Left Shift, SPACE");
    keySequence("R shift", "Press + release Right Shift, SPACE");
    keySequence("Return", "Press + release Return, SPACE");
    keySequence("kp Enter", "Keypad Enter, then SPACE");
    keySequence("Help Undo", "Help, then Undo, then SPACE");
    keySequence("Ctrl Alt", "Control, then Alternate, SPACE");
    keySequence("Caps", "Caps Lock (twice), then SPACE");
    keySequence("kp ( ) / *", "Keypad ( ) / * then SPACE");
    keySequence("cursor", "Up Left Down Right, then SPACE");
    keySequence("Ins Home", "Insert, Clr Home, then SPACE");
    keySequence("F1 F10", "F1, then F10, then SPACE");
    keySequence("shift+A", "Hold L Shift, A, let go, SPACE");
    keySequence("3 keys", "Hold Q, hold W, hold E, let go, SPACE");
}

static void u41_stuckKey(void)
{
    rec_test(0x41, "key held down during RESET");
    static const uint8_t r[2] = {0x80, 0x01};

    if(!waitSpace("Next: hold A during reset. SPACE")) {
        rec_xs("skipped", "");
        return;
    }
    prompt("Hold A down now (3 s)...");
    msleepInSuper(3000);
    ikDrain();                              // A's make code, repeats? (the IKBD doesn't repeat)
    ikSend(r, 2);
    int cnt = ikRecv(buf, sizeof(buf), 1000, 200);
    recBytes("reset reply", buf, cnt);
    prompt("Let go of A now (3 s)");
    cnt = ikCollect(buf, sizeof(buf), 3000);
    recBytes("after let go", buf, cnt);
}

//--------------------------------------------------
// mouse
typedef struct {
    int     packets;
    int32_t dx, dy;
    uint8_t hdrs[16];                       // header sequence, repeats left out
    int     nHdrs;
    int     keys;                           // key codes in between (other than SPACE)
    uint8_t keyCodes[16];
    int     minAbs;                         // smallest max(|dx|,|dy|) of the motion packets
} TMouseRun;

static uint8_t mouseRun(TMouseRun *m, const char *text)
{
    uint8_t p[8];
    uint32_t until;

    memset(m, 0, sizeof(*m));
    m->minAbs = 9999;
    prompt(text);
    until = getTicks() + 200 * 60;

    while(getTicks() < until) {
        int len = ikPacket(p, 100);
        if(len == 0) {
            continue;
        }
        if(len == 1) {
            if(p[0] == 0x39) {
                ikDrain();
                return 1;
            }
            if(p[0] == 0x01) {
                ikDrain();
                return 0;
            }
            if(p[0] == 0xb9 || p[0] == 0x81) {   // breaks of SPACE / ESC from before
                continue;
            }
            if(m->keys < 16) {
                m->keyCodes[m->keys] = p[0];
            }
            m->keys++;
            continue;
        }
        if(len == 3 && p[0] >= 0xf8 && p[0] <= 0xfb) {
            int8_t dx = (int8_t) p[1], dy = (int8_t) p[2];
            m->packets++;
            m->dx += dx;
            m->dy += dy;
            int a = dx < 0 ? -dx : dx;
            int b = dy < 0 ? -dy : dy;
            if(a < b) a = b;
            if(a && a < m->minAbs) m->minAbs = a;
            if(m->nHdrs == 0 || m->hdrs[m->nHdrs - 1] != p[0]) {
                if(m->nHdrs < 16) m->hdrs[m->nHdrs++] = p[0];
            }
            continue;
        }
        if(m->nHdrs < 16) m->hdrs[m->nHdrs++] = p[0];   // other packet - its header
    }
    return 0;
}

static const char *sign(int32_t v)
{
    return v > 0 ? "+" : (v < 0 ? "-" : "0");
}

static void recMove(const char *key, const char *text, uint8_t checkX)
{
    TMouseRun m;
    char k[24];

    if(!mouseRun(&m, text)) {
        rec_xs(key, "skipped");
        return;
    }
    ce_snprintf(k, sizeof(k), "%s %s sign", key, checkX ? "dx" : "dy");
    rec_xs(k, sign(checkX ? m.dx : m.dy));
    ce_snprintf(k, sizeof(k), "%s packets", key);
    rec_f(k, m.packets);
    ce_snprintf(k, sizeof(k), "%s dx", key);
    rec_f(k, m.dx);
    ce_snprintf(k, sizeof(k), "%s dy", key);
    rec_f(k, m.dy);
}

static void recClicks(const char *key, const char *text)
{
    TMouseRun m;
    char k[24];

    if(!mouseRun(&m, text)) {
        rec_xs(key, "skipped");
        return;
    }
    ce_snprintf(k, sizeof(k), "%s headers", key);
    recBytes(k, m.hdrs, m.nHdrs);
    ce_snprintf(k, sizeof(k), "%s keys", key);
    recBytes(k, m.keyCodes, m.keys > 16 ? 16 : m.keys);
}

static void u42_relMouse(void)
{
    rec_test(0x42, "relative mouse: directions, Y origin, buttons");
    ikReset();
    recMove("right", "Move mouse RIGHT, then SPACE", 1);
    recMove("left", "Move mouse LEFT, then SPACE", 1);
    recMove("down", "Move mouse DOWN (to you), SPACE", 0);
    SEND(0x0f);                             // Y=0 at bottom
    recMove("0F down", "Again DOWN (to you), then SPACE", 0);
    SEND(0x10);
    recClicks("left", "Click LEFT button, then SPACE");
    recClicks("right", "Click RIGHT button, then SPACE");
    recClicks("both", "Hold LEFT, click RIGHT, SPACE");
}

static void u43_threshold(void)
{
    rec_test(0x43, "0B threshold 20: smallest step reported");
    TMouseRun m;

    ikReset();
    SEND(0x0b, 0x14, 0x14);
    if(!mouseRun(&m, "Move mouse slowly around, SPACE")) {
        rec_xs("skipped", "");
        return;
    }
    rec_x("min step >= 20", m.packets ? (m.minAbs >= 20) : -1);
    rec_f("min step", m.minAbs);
    rec_f("packets", m.packets);
}

static void u44_buttonsAsKeys(void)
{
    rec_test(0x44, "07 04 mouse buttons as keys");
    ikReset();
    SEND(0x07, 0x04);
    recClicks("left", "Click LEFT button, then SPACE");
    recClicks("right", "Click RIGHT button, then SPACE");
}

static void u45_keycodeMouse(void)
{
    rec_test(0x45, "0A keycode mouse 10 x 10: cursor keys");
    ikReset();
    SEND(0x0a, 0x0a, 0x0a);
    TMouseRun m;
    if(mouseRun(&m, "Move mouse RIGHT a bit, SPACE")) {
        recBytes("right keys", m.keyCodes, m.keys > 4 ? 4 : m.keys);
        rec_f("right key count", m.keys);
    } else {
        rec_xs("right", "skipped");
    }
    if(mouseRun(&m, "Move mouse UP (away), SPACE")) {
        recBytes("up keys", m.keyCodes, m.keys > 4 ? 4 : m.keys);
    } else {
        rec_xs("up", "skipped");
    }
    recClicks("left", "Click LEFT button, then SPACE");
}

// absolute mouse: wait for a left click, the position after it
static uint8_t absClick(const char *key, const char *text)
{
    static const uint8_t q = 0x0d;
    uint32_t until = getTicks() + 200 * 60;
    uint8_t  downSeen = 0;

    prompt(text);
    while(getTicks() < until) {
        ikDrain();
        ikSend(&q, 1);
        replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 20);
        if(replyLen != 6 || replyBuf[0] != 0xf7) {
            continue;
        }
        if(replyBuf[1] & 0x04) downSeen = 1;    // left down since last
        if(downSeen && (replyBuf[1] & 0x08)) {  // and up again
            recBytes(key, replyBuf + 2, 4);
            return 1;
        }
    }
    rec_xs(key, "time out");
    return 0;
}

static void u46_absMouse(void)
{
    rec_test(0x46, "absolute mouse 0..767: corners, button action");
    ikReset();
    SEND(0x09, 0x02, 0xff, 0x02, 0xff);     // max 767 x 767
    SEND(0x0e, 0x00, 0x01, 0x00, 0x01, 0x00);
    if(!absClick("top left", "Mouse far UP-LEFT, click LEFT")) return;
    if(!absClick("bottom right", "Mouse far DOWN-RIGHT, click LEFT")) return;

    // 07 01: press reports the position by itself
    SEND(0x07, 0x01);
    prompt("Click LEFT once (no SPACE)");
    int cnt = ikRecv(buf, sizeof(buf), 30000, 300);
    recBytes("07 01 click", buf, cnt > 6 ? 6 : cnt);
    rec_x("07 01 bytes", cnt);
    SEND(0x07, 0x02);
    prompt("Click LEFT once more");
    cnt = ikRecv(buf, sizeof(buf), 30000, 300);
    recBytes("07 02 click", buf, cnt > 6 ? 6 : cnt);
    rec_x("07 02 bytes", cnt);
}

static void u47_pauseDisable(void)
{
    rec_test(0x47, "13 PAUSE with input, 12 DISABLE MOUSE");
    int cnt;

    if(!waitSpace("Next: 4 s of mouse + key A. SPACE")) {
        rec_xs("skipped", "");
        return;
    }
    ikReset();
    ikDrain();
    SEND(0x13);
    prompt("Move mouse, click LEFT, press A");
    msleepInSuper(4000);
    prompt("Stop.");
    SEND(0x11);
    cnt = ikRecv(buf, sizeof(buf), 300, 100);
    rec_f("after resume bytes", cnt);
    int i, hasA = 0, hasBtn = 0, hasMove = 0;
    for(i=0; i<cnt && i<(int) sizeof(buf); i++) {      // a rough look - packets not parsed
        if(buf[i] == 0x1e) hasA = 1;
        if(buf[i] == 0xfa) hasBtn = 1;
        if(buf[i] >= 0xf8 && buf[i] <= 0xfb) hasMove = 1;
    }
    rec_x("A queued", hasA);
    rec_x("left btn queued", hasBtn);
    rec_x("mouse queued", hasMove);

    if(!waitSpace("Next: mouse disabled, 4 s. SPACE")) {
        rec_xs("disable", "skipped");
        return;
    }
    SEND(0x12);
    prompt("Move mouse, click both buttons");
    cnt = ikCollect(buf, sizeof(buf), 4000);
    prompt("Stop.");
    recBytes("12 got", buf, cnt > 16 ? 16 : cnt);
    rec_x("12 bytes", cnt);
    SEND(0x08);
}

void userTests(void)
{
    rec_comment("keyboard + mouse tests - follow the prompts");
    u40_keys();
    u41_stuckKey();
    u42_relMouse();
    u43_threshold();
    u44_buttonsAsKeys();
    u45_keycodeMouse();
    u46_absMouse();
    u47_pauseDisable();
    ikReset();
}

//--------------------------------------------------
// joystick in port 1
static void joyEvents(const char *key, const char *text)
{
    uint8_t p[8];
    uint8_t seq[16];
    int n = 0;
    uint32_t until = getTicks() + 200 * 60;

    prompt(text);
    while(getTicks() < until) {
        int len = ikPacket(p, 100);
        if(len == 1 && p[0] == 0x39) {
            ikDrain();
            recBytes(key, seq, n);
            return;
        }
        if(len == 1 && p[0] == 0x01) {
            ikDrain();
            rec_xs(key, "skipped");
            return;
        }
        if(len == 2 && p[0] == 0xff && n < 16) {    // joystick 1 event - its state byte
            seq[n++] = p[1];
        }
    }
    rec_xs(key, "time out");
}

static void j60_events(void)
{
    rec_test(0x60, "joystick 1 events (14)");
    ikReset();
    SEND(0x14);
    joyEvents("up", "Joystick UP, let go, then SPACE");
    joyEvents("down", "Joystick DOWN, let go, SPACE");
    joyEvents("left", "Joystick LEFT, let go, SPACE");
    joyEvents("right", "Joystick RIGHT, let go, SPACE");
    joyEvents("fire", "Joystick FIRE, let go, SPACE");
    joyEvents("up+right", "Hold UP+RIGHT, let go, SPACE");
}

static void j61_interrogate(void)
{
    rec_test(0x61, "15 interrogation mode, 16 while held");
    static const uint8_t q = 0x16;

    if(!waitSpace("Next: hold RIGHT+FIRE 3 s. SPACE")) {
        rec_xs("skipped", "");
        return;
    }
    ikReset();
    SEND(0x15);
    prompt("Hold joystick RIGHT + FIRE now");
    msleepInSuper(2000);
    int cnt = ikCollect(buf, sizeof(buf), 1000);
    rec_x("events in mode 15", cnt);
    ikSend(&q, 1);
    replyLen = ikRecv(replyBuf, sizeof(replyBuf), 300, 30);
    if(replyLen == 3) {
        rec_xh("16 hdr", replyBuf[0]);
        rec_xh("16 j1", replyBuf[2]);
    } else {
        recBytes("16", replyBuf, replyLen);
    }
    prompt("Let go.");
    msleepInSuper(1000);
}

static void j62_monitoring(void)
{
    rec_test(0x62, "17 monitoring / 18 fire monitoring while held");

    if(!waitSpace("Next: hold UP+FIRE 3 s. SPACE")) {
        rec_xs("skipped", "");
        return;
    }
    ikReset();
    prompt("Hold joystick UP + FIRE now");
    msleepInSuper(1500);
    ikDrain();
    SEND(0x17, 0x05);
    int cnt = ikCollect(buf, sizeof(buf), 500);
    if(cnt >= 2) {
        rec_xh("17 fire bits", buf[0] & 0x03);
        rec_xh("17 j1", buf[1] & 0x0f);
    } else {
        rec_x("17 bytes", cnt);
    }
    SEND(0x18);
    cnt = ikCollect(buf, sizeof(buf), 300);
    ikReset();
    int i, ff = 0;
    for(i=8; i<cnt && i<(int) sizeof(buf); i++) {      // first few may be from before
        if(buf[i] == 0xff) ff++;
    }
    rec_x("18 all-ones bytes > 0", ff > 0);
    rec_f("18 bytes", cnt);
    prompt("Let go.");
    msleepInSuper(1000);
}

void joyTests(void)
{
    rec_comment("joystick tests - joystick in port 1 (not the mouse port)");
    j60_events();
    j61_interrogate();
    j62_monitoring();
    ikReset();
}
