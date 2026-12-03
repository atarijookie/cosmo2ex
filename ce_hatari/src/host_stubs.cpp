// Host stubs of the ce_pico_hdd parts which are hardware only or not emulated yet:
// - neopixel.cpp  - status LED
// - ikbd.cpp      - keyboard / mouse pass-through (Hatari has its own IKBD)
// - fw_update.cpp - OTA update; the commands are drained, so the stream to the host stays in sync
// - sting_net.cpp - raw ethernet for STinG / MiNTnet on W6100 MACRAW (not emulated yet - those commands go to the host)
#include <Arduino.h>
#include <Ethernet.h>

#include "defs.h"
#include "utils.h"
#include "neopixel.h"
#include "ikbd.h"
#include "fw_update.h"
#include "sting_net.h"

extern EthernetClient clientHdd;

//--------------------------------------------------------
// neopixel.cpp
static const char* ledText(uint8_t step)
{
    switch(step) {
        case LED_STEP_SETUP:        return "setup";
        case LED_STEP_CORE1:        return "core 1 running";
        case LED_STEP_ETHERNET:     return "ethernet";
        case LED_STEP_GOT_IP:       return "got IP";
        case LED_STEP_CONNECTING:   return "connecting to host";
        default:                    return "?";
    }
}

void ledSetInitStep(uint8_t step)
{
    static uint8_t prev = 0;
    if(step != prev) {
        prev = step;
        debug("LED: %s\n", ledText(step));
    }
}

void ledSetError(uint8_t code)                                          { debug("LED: error %d\n", code); }
void ledSetRunning(void)                                                {}
void ledSetRunningColors(const uint8_t* acsiRgb, const uint8_t* scsiRgb) { (void) acsiRgb; (void) scsiRgb; }
void neopixelInit(void)                                                 {}
void neopixelProcess(void)                                              {}
void neopixelSendFrame(uint pin, uint32_t grb)                          { (void) pin; (void) grb; }

void haltWithError(uint8_t code)
{
    debug("HALT with error %d\n", code);
    while(true) {
        sleep_ms(1000);
    }
}

//--------------------------------------------------------
// ikbd.cpp
void ikbdInit(void) {}
void ikbdProcessing(void) {}

//--------------------------------------------------------
// fw_update.cpp
void fwInfoInit(void) {}
void fwTrialLoop(bool hostConnected) { (void) hostConnected; }
void fwInfoResetSent(void) {}
void fwInfoSendIfNeeded(void) {}
void fwUpdateAbort(const char* why) { (void) why; }

bool fwUpdateIsCommand(uint16_t cmdCode)
{
    return cmdCode >= CMD_FW_UPDATE_START && cmdCode <= CMD_FW_UPDATE_ABORT;
}

uint32_t fwUpdatePayloadToWaitFor(uint16_t cmdCode, uint32_t len)
{
    (void) cmdCode;
    return MIN(len, 64);
}

void fwUpdateCommand(uint16_t cmdCode, uint32_t len)
{
    debug("fwUpdateCommand %02X - not supported in emulation, dropping %u bytes\n", cmdCode, len);

    uint32_t start = millis();
    while(len > 0 && (millis() - start) < 2000) {
        uint8_t tmp[256];
        int r = clientHdd.read(tmp, MIN(len, sizeof(tmp)));
        if(r > 0) {
            len -= r;
        }
    }
}

//--------------------------------------------------------
// sting_net.cpp
bool stingNetCommand(uint8_t *cmd, uint32_t cmdLen) { (void) cmd; (void) cmdLen; return false; }
bool stingNetOwnsWrite(void) { return false; }
void stingNetWriteData(uint8_t *data, uint32_t len) { (void) data; (void) len; }
void stingNetProcess(void) {}
