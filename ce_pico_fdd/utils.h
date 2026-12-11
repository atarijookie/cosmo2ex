#ifndef __UTILS_H__
#define __UTILS_H__

#include <string>
#include <cstdint>

uint16_t getWord(uint8_t *bfr);
uint32_t getDword(uint8_t *bfr);
uint32_t get24bits(uint8_t *bfr);
void storeWord(uint8_t *bfr, uint16_t val);
void storeDword(uint8_t *bfr, uint32_t val);
void store24bits(uint8_t *bfr, uint32_t val);
void storeHeader(uint8_t *bfr, uint16_t atnCode, uint32_t txLen);

extern uint32_t timerEndMillis;
extern volatile uint8_t hasTimedOut;
// void timeoutClear(void);
// void timeoutStart(uint32_t durationMs);
// void cmdTimeoutChangeLength(uint32_t newPeriod);

#ifdef ARDUINO
extern "C" unsigned long millis(void);  // from the arduino core
#else
uint32_t millis(void);                  // from the test fakes
#endif

void BIT_INVERT(int pin);

void debug(const char *fmt, ...);
void debugPutc(char c);             // raw, to the debug UART - uart0 on GP0, or uart1 on KEYB_TX with the debug dongle

extern bool debugToIkbd;            // debug output on KEYB_TX (debug dongle / DEBUG_TO_IKBD), IKBD off

#endif
