//--------------------------------------------------
// test_ikbd - records what the IKBD answers to the commands of the IKBD protocol (Atari, 02/26/1985), like
// test_sting / test_filesystem do (common/rec.h). It doesn't decide what's right: run it once on a real IKBD
// (no injector) -> IKBDREAL.LOG, once through the CE IKBD -> IKBDCE.LOG, and compare them:
//   sting_server/sting_diff.py IKBDREAL.LOG IKBDCE.LOG       (exact values must match, fuzzy shown with --fuzzy)
//
// While the tests run the IKBD interrupt is off and the ACIA is polled - TOS gets nothing. At the end the IKBD is
// RESET and the TOS time is written back to its clock (the clock tests change it).
//--------------------------------------------------
#include <mint/osbind.h>

#include "../common/helpers.h"
#include "../common/rec.h"
#include "../common/version.h"
#include "ik.h"

#define PART_AUTO   1
#define PART_USER   2
#define PART_JOY    4

extern const char *autoRunArgs;         // ../main.c: "<R|C|O>" when started from CE_TESTS.INF, else 0

// The tests run in supervisor mode (ACIA, MFP, _hz_200) through Supexec(), on a stack of their own: the TOS
// supervisor stack is small, the tests nest GEMDOS calls (log writes). Not Super(0) / Super(old): TOS 1.0x
// Super(old) puts back the user stack pointer saved by Super(0), so the stack pointer must not move between the
// two - and GCC moves it (deferred pops of call arguments), the function then returns to a wrong address.
static int     partsToRun;
static uint32_t superStack[1536];          // 6 kB

static void testsBody(void)
{
    ikIrqOff();

    if(partsToRun & PART_AUTO) autoTests();
    if(partsToRun & PART_USER) userTests();
    if(partsToRun & PART_JOY)  joyTests();

    ikReset();                              // defaults - relative mouse, joystick events; what TOS expects
    ikIrqOn();
}

static int32_t testsOnOwnStack(void)        // Supexec() callback: testsBody() on superStack
{
    void *top = superStack + sizeof(superStack) / sizeof(superStack[0]);

    __asm__ volatile(
        "move.l  %%sp,%%d1          \n\t"
        "move.l  %0,%%sp            \n\t"
        "move.l  %%d1,-(%%sp)       \n\t"     // the TOS stack, to go back to
        "jsr     %1                 \n\t"
        "move.l  (%%sp),%%sp        \n\t"
        :
        : "a" (top), "m" (*(char *) testsBody)
        : "d0", "d1", "a0", "a1", "memory", "cc");
    return 0;
}

static void flushKeys(void)                 // empty the TOS keyboard buffer
{
    while(Bconstat(2)) {
        Bconin(2);
    }
}

static void runParts(const char *logName, int parts)
{
    char tmp[64];

    ce_printf("\33E");
    if(!rec_init(logName)) {
        return;
    }

    rec_comment("IKBD protocol test log, format: <test> <#|=|~> <key> <value>, bytes in hex");
    uint16_t tos = getTOSversion();
    ce_snprintf(tmp, sizeof(tmp), "TOS %x.%02x", tos >> 8, tos & 0xff);
    rec_comment(tmp);

    partsToRun = parts;
    // The key that started this (menu choice / drive letter) must be released while TOS still gets the IKBD data:
    // with the interrupt off it would miss the break code and auto-repeat the key into its buffer during the tests.
    msleep(500);
    flushKeys();
    Supexec(testsOnOwnStack);
    msleep(300);                            // anything the IKBD sent after the end (reset, mouse) - not keys for us
    flushKeys();

    Settime(((uint32_t) Tgetdate() << 16) | Tgettime());   // the GEMDOS time back to the IKBD clock

    rec_done();
    if(!autoRunArgs) {
        ce_printf("Press any key.\n");
        Cnecin();
    }
}

int test_ikbd_main(void)
{
    const char *logName = 0;

    if(autoRunArgs) {                       // CE_TESTS.INF: automatic part, no keys
        char k = autoRunArgs[0];
        runParts(k == 'R' ? "IKBDREAL.LOG" : (k == 'C' ? "IKBDCE.LOG" : "IKBDTEST.LOG"), PART_AUTO);
        return 0;
    }

    ce_printf("\33E\33p[ IKBD protocol test ]\33q\n\n");
    ce_printf("Records the IKBD replies to a log, to\n");
    ce_printf("compare a real IKBD with the CE one.\n\n");
    ce_printf("Which IKBD is this?\n");
    ce_printf(" \33p[ R ]\33q real, no injector -> IKBDREAL.LOG\n");
    ce_printf(" \33p[ C ]\33q CE / injector     -> IKBDCE.LOG\n");
    ce_printf(" \33p[ O ]\33q other             -> IKBDTEST.LOG\n");

    while(!logName) {
        char key = (char) Cnecin();
        if(key >= 'a' && key <= 'z') key -= 32;
        if(key == 'R') logName = "IKBDREAL.LOG";
        if(key == 'C') logName = "IKBDCE.LOG";
        if(key == 'O') logName = "IKBDTEST.LOG";
        if(key == 'Q' || key == 27) return 0;
    }

    while(1) {
        ce_printf("\33E\33p[ IKBD protocol test ]\33q  %s\n\n", logName);
        ce_printf(" \33p[ A ]\33q automatic, ~1 min - don't\n");
        ce_printf("       touch keyboard, mouse, joystick\n");
        ce_printf(" \33p[ I ]\33q keyboard + mouse, with prompts\n");
        ce_printf(" \33p[ J ]\33q joystick in port 1, prompts\n");
        ce_printf(" \33p[ F ]\33q full: A + I + J\n");
        ce_printf(" \33p[ Q ]\33q quit\n\n");
        ce_printf("In I / J the keys go to the test, not\n");
        ce_printf("TOS: SPACE ends a step, ESC skips it.\n");
        ce_printf("Each run writes the log anew.\n");

        char key = (char) Cnecin();
        if(key >= 'a' && key <= 'z') key -= 32;

        int parts = 0;
        if(key == 'A') parts = PART_AUTO;
        if(key == 'I') parts = PART_USER;
        if(key == 'J') parts = PART_JOY;
        if(key == 'F') parts = PART_AUTO | PART_USER | PART_JOY;
        if(key == 'Q' || key == 27) break;

        if(parts) {
            runParts(logName, parts);
        }
    }
    return 0;
}
