// Host replacement of ce_pico_hdd/utils.cpp - that file is all hardware (alarm pool, PIO UART debug output, EEPROM,
// flash unique ID, GPIO registers). The byte helpers below are copied from it 1:1, keep them in sync.
//
// Environment:
//   CE_MAC    - MAC address of the emulated device, e.g. 02:ce:ee:00:00:01 (default: see ceDevDefaultMac())
//   CE_IDS    - enabled IDs before the host sends its config, hex bit mask (default 01)
//   CE_LOG    - debug output to this file (default: stderr)
//   CE_DEBUG  - 0: no debug output
#include <Arduino.h>

#include <chrono>
#include <mutex>
#include <thread>

#include "defs.h"
#include "utils.h"

volatile bool hasTimedOut = false;
uint32_t timerEndMillis;

struct TSettings settings;
bool debugToIkbd = false;

uint8_t ceDevDefaultMacLastByte = 1;    // set by ceDevStart() - different MAC for each interface type

//--------------------------------------------------------
// copied from utils.cpp
uint16_t getWord(uint8_t *bfr)
{
    return (((uint16_t) bfr[0]) << 8) | bfr[1];
}

uint32_t getDword(uint8_t *bfr)
{
    return (((uint32_t) bfr[0]) << 24) | (((uint32_t) bfr[1]) << 16) | (((uint32_t) bfr[2]) << 8) | bfr[3];
}

uint32_t get24bits(uint8_t *bfr)
{
    return (((uint32_t) bfr[0]) << 16) | (((uint32_t) bfr[1]) << 8) | bfr[2];
}

void storeWord(uint8_t *bfr, uint16_t val)
{
    bfr[0] = val >> 8;
    bfr[1] = val;
}

void storeDword(uint8_t *bfr, uint32_t val)
{
    bfr[0] = val >> 24;
    bfr[1] = val >> 16;
    bfr[2] = val >>  8;
    bfr[3] = val;
}

void store24bits(uint8_t *bfr, uint32_t val)
{
    bfr[0] = val >> 16;
    bfr[1] = val >>  8;
    bfr[2] = val;
}

void storeHeader(uint8_t *bfr, uint16_t atnCode, uint32_t txLen)
{
    storeDword(bfr, 0xc050d1c5);
    storeWord(bfr + 4, atnCode);
    storeDword(bfr + 6, txLen);
}

void longTimeout_basedOnSectorCount(uint16_t sectorCount)
{
    uint32_t mbCount       = (sectorCount >> 11) + 1;
    uint32_t timeoutSecs   = mbCount       * CMD_TIMEOUT_SECS_PER_MB;
    uint32_t timeoutPeriod = timeoutSecs   * CMD_TIMEOUT_ONESECOND;

    uint32_t timeoutDuration = MIN(timeoutPeriod, 30000);
    cmdTimeoutChangeLength(timeoutDuration);
}

//--------------------------------------------------------
// timeout - the pico uses an alarm, here a thread sets hasTimedOut when the deadline passes
static std::mutex timerLock;
static bool timerRunning = false;
static uint32_t timerDeadline;
static std::once_flag timerThreadOnce;

static void timerThread(void)
{
    while(true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

        std::lock_guard<std::mutex> lk(timerLock);
        if(timerRunning && (int32_t) (millis() - timerDeadline) >= 0) {
            timerRunning = false;
            hasTimedOut = true;
        }
    }
}

void timeoutStart(uint32_t durationMs)
{
    std::call_once(timerThreadOnce, []() { std::thread(timerThread).detach(); });

    std::lock_guard<std::mutex> lk(timerLock);
    hasTimedOut = false;
    timerDeadline = millis() + durationMs;
    timerEndMillis = timerDeadline;
    timerRunning = true;
}

void timeoutClear(void)
{
    std::lock_guard<std::mutex> lk(timerLock);
    timerRunning = false;
    hasTimedOut = false;
}

void cmdTimeoutChangeLength(uint32_t newPeriod)
{
    timeoutClear();
    timeoutStart(newPeriod);
}

//--------------------------------------------------------
// settings - in RAM only, the host sends the enabled IDs and LED colors on each connect
void makeMacFromBoardId(uint8_t *mac)
{
    const char* env = getenv("CE_MAC");
    unsigned int m[6];

    if(env && sscanf(env, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
        for(int i=0; i<6; i++) {
            mac[i] = m[i];
        }
        return;
    }

    // locally administered, 02:ce:ee (emulated) + interface type
    uint8_t def[6] = {0x02, 0xce, 0xee, 0x00, 0x00, ceDevDefaultMacLastByte};
    memcpy(mac, def, 6);
}

void saveSettings(void)
{
    settings.magic = SETTINGS_MAGIC;
}

void loadSettings(void)
{
    memset(&settings, 0, sizeof(settings));
    settings.magic = SETTINGS_MAGIC;

    const char* ids = getenv("CE_IDS");
    settings.enabledIDs = ids ? (uint8_t) strtoul(ids, NULL, 16) : 0x01;
    if(settings.enabledIDs == 0) {
        settings.enabledIDs = 0x01;
    }

    settings.ikbdEnabled = 0;
    makeMacFromBoardId(settings.mac);
}

// The host sends CMD_LED_COLORS right after CMD_ACSI_CONFIG on each connect - so this means: the config is here.
volatile bool ceDevConfigReceived = false;

void ledColorsReceived(const uint8_t* acsiRgb, const uint8_t* scsiRgb)
{
    ceDevConfigReceived = true;
    memcpy(settings.ledAcsi, acsiRgb, 3);
    memcpy(settings.ledScsi, scsiRgb, 3);
}

//--------------------------------------------------------
// debug output
static std::mutex debugLock;
static FILE* debugOut = NULL;
static bool debugOn = true;
static bool atLineStart = true;

bool debugDongleDetect(void)
{
    return false;
}

void debugInit(void)
{
    std::lock_guard<std::mutex> lk(debugLock);

    const char* dbg = getenv("CE_DEBUG");
    debugOn = !(dbg && strcmp(dbg, "0") == 0);

    const char* path = getenv("CE_LOG");
    debugOut = (path && *path) ? fopen(path, "a") : NULL;
    if(!debugOut) {
        debugOut = stderr;
    }
}

// called in the core 0 loop each time - core 0 has nothing to do here, so wait for something to happen
void debugFromQueue(void)
{
    hostIdleWait(2);
}

void debug(const char *fmt, ...)
{
    if(!debugOn) {
        return;
    }

    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    std::lock_guard<std::mutex> lk(debugLock);
    FILE* out = debugOut ? debugOut : stderr;

    for(char* p = buf; *p; p++) {
        if(atLineStart) {
            uint32_t ms = millis();
            fprintf(out, "[ce%d %5u.%03u] ", get_core_num(), ms / 1000, ms % 1000);
            atLineStart = false;
        }

        fputc(*p, out);

        if(*p == '\n') {
            atLineStart = true;
        }
    }

    fflush(out);
}

void dump_gpio(uint gpio)
{
    (void) gpio;
}
