#ifndef _IK_H_
#define _IK_H_

// test_ikbd: low level IKBD access by polling the ACIA (the IKBD interrupt is off while the tests run, so TOS doesn't
// eat the replies) + helpers to record what came back (common/rec.h). All of it runs in supervisor mode.

#include <stdint.h>

void     ikIrqOff(void);                    // MFP: keyboard / MIDI interrupt off, drop what's waiting
void     ikIrqOn(void);

uint8_t  ikSend(const uint8_t *b, int n);   // 1 = all sent
int      ikRecv(uint8_t *buf, int max, int firstMs, int gapMs);    // bytes until a gap - count (all, even past max)
int      ikCollect(uint8_t *buf, int max, int ms);                 // all bytes in a fixed time window - count
void     ikDrain(void);                     // drop everything waiting, until 40 ms of silence
int      ikReset(void);                     // 0x80 0x01 + wait for its reply - count of reply bytes
int      ikPacket(uint8_t *p, int waitMs);  // one whole packet / key code by its header - length, 0 on time out

extern uint32_t ikFirstByteTicks;           // ikRecv(): 200 Hz ticks from its start to the first byte

uint32_t msToTicks(int ms);

// record helpers - bytes as "F6 08 00 ..." ("-" when nothing came)
void recBytes (const char *key, const uint8_t *b, int n);          // exact
void recBytesF(const char *key, const uint8_t *b, int n);          // fuzzy

// send cmd, record the reply (exact) under key, reply also stays in replyBuf / replyLen
extern uint8_t replyBuf[64];
extern int     replyLen;
void query(const char *key, const uint8_t *cmd, int n);

// the tests
void autoTests(void);                       // no user input, 0x01 - 0x3f
void userTests(void);                       // keyboard + mouse with prompts, 0x40 - 0x5f
void joyTests(void);                        // joystick in port 1 with prompts, 0x60 - 0x6f

// prompts in interactive tests: the keys come straight from the IKBD (TOS doesn't get them)
void    prompt(const char *text);           // shown on the bottom line of the screen
uint8_t waitSpace(const char *text);        // prompt + wait for SPACE (1) or ESC / time out (0)

#endif
