/*
    ce_input.c - scripted keyboard / mouse input for Hatari runs (cosmo2ex/ce_hatari), so tests can press keys during the
    boot (e.g. the CE_DD boot drive prompt) and click through GEM (desktop, XControl). See ../README.md.

    CE_INPUT=<file>: lines "<vbl> <action>", run when the emulation gets to that VBL. The VBL count is this file's own
    count since the start - a warm reset doesn't restart it (Hatari's VBL counter does). '#' starts a comment.
    An action waits until the one before it is complete (a mouse move takes some VBLs), so a line with a VBL that is
    already over runs right after the previous one - "0 <action>" lines run one after the other.

      key <c>           press + release a key: one letter / digit, or an ST scan code (e.g. 0x1c Return, 0x39 Space)
      keydown <c>       keyup <c>        hold / release (e.g. 0x2a left Shift, 0x1d Control)
      type <text>       the letters / digits / spaces of text, one key every 2 VBLs
      mouse <x> <y>     the pointer to x, y in Atari screen pixels: to 0, 0 first (down, left, up - around the menu bar,
                        GEM opens a menu when the pointer is over its title), then down to y and right to x
      move <dx> <dy>    relative move
      click             left button down, up 2 VBLs later (rclick: the right one)
      dclick            double click
      down / up         left button down / up (drag)
      shot <file>       screenshot (PNG, as --screenshot-format) of a freshly drawn frame; a name without a path goes to
                        $CE_SHOT_DIR (run.sh: the out dir)
      wait <vbls>       nothing for that many VBLs
      hatari-... <...>  passed to Hatari's remote control (control.c), e.g. "hatari-debug r", "hatari-event keypress 0x01"

    Screenshots: Hatari's are 2x in low / medium res (Y in medium), with the borders - Atari x = (png x - 96) / 2, y = (png
    y - 58) / 2 in ST low res. The pointer position as TOS has it: line-A GCURX / GCURY (line-A base - $25A / - $258).

    The pointer moves at most MOVE_STEP pixels a VBL - the IKBD sends at most 127 a packet and drops what doesn't fit in
    its buffer. TOS / GEM doesn't accelerate the mouse, so the moves are 1:1 in screen pixels.
*/
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "main.h"
#include "control.h"
#include "ikbd.h"
#include "configuration.h"
#include "video.h"
#include "ce_hatari.h"

#define MAX_LINES       1024
#define MOVE_STEP       120                 /* one IKBD packet a VBL (max 127) */
#define PIN_DISTANCE    1024                /* more than any screen - the pointer ends at the edge */
#define SETTLE_VBLS     4                   /* after a move: the IKBD sends the rest, TOS draws the pointer there */

typedef struct {
    long vbl;
    char text[200];
} InputLine;

static InputLine *lines;
static int lineCount, lineNext;
static long vblCount;                       /* VBLs since the start */
static long busyUntil;                      /* the current action needs the VBLs till then */

static int moveDx, moveDy;                  /* rest of the current mouse move segment */
static int segDx[5], segDy[5];              /* the next segments of a move (mouse <x> <y>: pin + 2 moves) */
static int segCount, segNext;
static int buttonUpAt, clicksLeft;          /* click / dclick: the button goes up at this VBL, more clicks after */
static int typePos;                         /* type: next char in the current line */
static char shotFile[200];                  /* shot: the screenshot to take when the frame is drawn */
static long shotAt;
static int shotFrameSkips;

static void loadScript(void)
{
    static int loaded;
    if (loaded) {
        return;
    }
    loaded = 1;

    const char *path = getenv("CE_INPUT");
    if (!path || !path[0]) {
        return;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[ce-input] can't open %s\n", path);
        return;
    }

    lines = calloc(MAX_LINES, sizeof(InputLine));
    char buf[256];
    while (lineCount < MAX_LINES && fgets(buf, sizeof(buf), f)) {
        char *p = buf;
        char *hash = strchr(p, '#');
        if (hash) {
            *hash = 0;
        }
        char *end;
        long vbl = strtol(p, &end, 0);
        if (end == p) {                     /* empty / comment line */
            continue;
        }
        while (isspace((unsigned char) *end)) {
            end++;
        }
        size_t len = strlen(end);
        while (len > 0 && isspace((unsigned char) end[len - 1])) {
            end[--len] = 0;
        }
        if (len == 0) {
            continue;
        }
        lines[lineCount].vbl = vbl;
        snprintf(lines[lineCount].text, sizeof(lines[lineCount].text), "%s", end);
        lineCount++;
    }
    fclose(f);
    fprintf(stderr, "[ce-input] %d actions from %s\n", lineCount, path);
}

static void control(const char *fmt, const char *arg)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd), fmt, arg);
    Control_ProcessBuffer(cmd);
}

static void buttons(int left, int right)
{
    control(left ? "hatari-event leftdown" : "hatari-event leftup", "");
    control(right ? "hatari-event rightdown" : "hatari-event rightup", "");
}

/* the multi-VBL parts of actions -> 1: still busy */
static int stepRunning(void)
{
    if (moveDx || moveDy) {
        int dx = moveDx > MOVE_STEP ? MOVE_STEP : (moveDx < -MOVE_STEP ? -MOVE_STEP : moveDx);
        int dy = moveDy > MOVE_STEP ? MOVE_STEP : (moveDy < -MOVE_STEP ? -MOVE_STEP : moveDy);
        KeyboardProcessor.Mouse.dx += dx;
        KeyboardProcessor.Mouse.dy += dy;
        moveDx -= dx;
        moveDy -= dy;
        if (!moveDx && !moveDy) {
            if (segNext < segCount) {       /* the next segment */
                moveDx = segDx[segNext];
                moveDy = segDy[segNext];
                segNext++;
            } else {                        /* done - let the IKBD send the rest and TOS draw the pointer */
                busyUntil = vblCount + SETTLE_VBLS;
            }
        }
        return 1;
    }

    if (buttonUpAt) {
        if (vblCount < buttonUpAt) {
            return 1;
        }
        buttons(0, 0);
        buttonUpAt = 0;
        if (clicksLeft > 0) {               /* the next click of a double click */
            clicksLeft--;
            busyUntil = vblCount + 2;
            buttonUpAt = -1;                /* down at busyUntil, see below */
        }
        return 1;
    }
    return vblCount < busyUntil;
}

/* starts the action of a line -> 1: done with the line, 0: it needs more VBLs (type) */
static int startAction(const char *text)
{
    char word[32] = "";
    const char *arg = text;
    sscanf(text, "%31s", word);
    arg += strlen(word);
    while (isspace((unsigned char) *arg)) {
        arg++;
    }

    if (!strcmp(word, "key")) {
        control("hatari-event keypress %s", arg);
        busyUntil = vblCount + 2;
    } else if (!strcmp(word, "keydown") || !strcmp(word, "keyup")) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "hatari-event %s %%s", word);
        control(cmd, arg);
        busyUntil = vblCount + 1;
    } else if (!strcmp(word, "type")) {
        char c = arg[typePos];
        if (!c) {
            typePos = 0;
            return 1;
        }
        if (c == ' ') {
            control("hatari-event keypress 0x39", "");
        } else {
            char one[2] = { c, 0 };
            control("hatari-event keypress %s", one);
        }
        typePos++;
        busyUntil = vblCount + 2;
        return 0;
    } else if (!strcmp(word, "mouse")) {
        int x = 0, y = 0;
        sscanf(arg, "%d %d", &x, &y);
        /* to 0, 0 without crossing the menu bar (GEM opens a menu when the pointer is over its title): down, left along the
         * bottom, up the left edge (left of the first title); then down to y, right to x */
        int seg[5][2] = { { 0, PIN_DISTANCE }, { -PIN_DISTANCE, 0 }, { 0, -PIN_DISTANCE }, { 0, y }, { x, 0 } };
        for (segCount = 0; segCount < 5; segCount++) {
            segDx[segCount] = seg[segCount][0];
            segDy[segCount] = seg[segCount][1];
        }
        segNext = 1;
        moveDx = segDx[0];
        moveDy = segDy[0];
    } else if (!strcmp(word, "move")) {
        segCount = segNext = 0;
        sscanf(arg, "%d %d", &moveDx, &moveDy);
    } else if (!strcmp(word, "click") || !strcmp(word, "rclick") || !strcmp(word, "dclick")) {
        buttons(word[0] != 'r', word[0] == 'r');
        buttonUpAt = vblCount + 2;
        clicksLeft = (word[0] == 'd') ? 1 : 0;
    } else if (!strcmp(word, "down") || !strcmp(word, "up")) {
        buttons(word[0] == 'd', 0);
        busyUntil = vblCount + 1;
    } else if (!strcmp(word, "shot")) {
        /* fast forward skips drawing frames - the last drawn one can be VBLs old: no skips till the screenshot */
        const char *dir = getenv("CE_SHOT_DIR");          /* run.sh: the out dir, for names without a path */
        if (arg[0] != '/' && dir && dir[0]) {
            snprintf(shotFile, sizeof(shotFile), "%s/%s", dir, arg);
        } else {
            snprintf(shotFile, sizeof(shotFile), "%s", arg);
        }
        shotFrameSkips = nFrameSkips;
        nFrameSkips = 0;
        shotAt = vblCount + 2;
    } else if (!strcmp(word, "wait")) {
        busyUntil = vblCount + atol(arg);
    } else if (!strncmp(word, "hatari-", 7)) {
        control("%s", text);
    } else {
        fprintf(stderr, "[ce-input] unknown action: %s\n", text);
    }
    return 1;
}

void CeInput_Vbl(void)
{
    loadScript();
    vblCount++;

    if (!lines) {
        return;
    }

    if (buttonUpAt == -1) {                 /* double click: the 2nd press */
        if (vblCount < busyUntil) {
            return;
        }
        buttons(1, 0);
        buttonUpAt = vblCount + 2;
        return;
    }

    if (shotAt) {
        if (vblCount < shotAt) {
            nFrameSkips = 0;                /* auto frame skip may have changed it */
            return;
        }
        control("hatari-debug screenshot %s", shotFile);
        nFrameSkips = shotFrameSkips;
        shotAt = 0;
    }

    if (stepRunning()) {
        return;
    }

    while (lineNext < lineCount && lines[lineNext].vbl <= vblCount) {
        if (typePos == 0) {
            fprintf(stderr, "[ce-input] VBL %ld: %s\n", vblCount, lines[lineNext].text);
        }
        if (!startAction(lines[lineNext].text)) {
            return;                         /* the same line again on the next VBL (type) */
        }
        lineNext++;
        if (moveDx || moveDy || buttonUpAt || vblCount < busyUntil) {
            return;                         /* this action takes VBLs - the next line after it */
        }
    }
}
