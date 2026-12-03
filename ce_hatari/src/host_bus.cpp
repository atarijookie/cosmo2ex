// The bus side of core 1 - replaces bridge_acsi.cpp / bridge_scsi.cpp (PIO), and the ce_dev.h API for the emulator.
//
// The emulator thread calls ceDevCommand(), which hands the command bytes to core 1 and then serves its requests
// (data to / from the Atari) until core 1 sends the status byte. Core 1 runs the unchanged command_handling.cpp /
// core1_main_loop.cpp / boot_status.cpp, which call the functions below where they would drive the PIO.
#include <Arduino.h>

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "defs.h"
#include "bridge.h"
#include "utils.h"
#include "../include/ce_dev.h"

extern uint8_t brStat;
extern volatile bool connected;
extern volatile bool core1running;
extern uint8_t ceDevDefaultMacLastByte;
extern volatile bool ceDevConfigReceived;

void setup(void);
void loop(void);

namespace {

enum { REQ_NONE, REQ_TO_ATARI, REQ_FROM_ATARI, REQ_WRITE_START };

std::mutex m;
std::condition_variable cvDev;      // core 1 waits on it: new command, request done, command ended
std::condition_variable cvBus;      // emulator waits on it: request from core 1, command ended

struct {
    bool active;                    // command in progress - emulator waits in ceDevCommand()
    int result;                     // status byte or CE_DEV_* when active goes false

    uint8_t id;
    uint8_t bytes[32];
    int len;
    int pos;                        // command bytes taken by core 1

    int req;                        // REQ_* from core 1, served by the emulator thread
    const uint8_t* rd;
    uint8_t* wr;
    uint32_t reqLen;
    bool reqDone;
    bool reqOk;

    uint32_t trans;                 // command counter - a late request of a command the emulator gave up on must not
                                    // get into the next command
} b;

uint32_t devTrans;                  // the command core 1 works on

int curMode = MODE_UNKNOWN;
bool started = false;

// end of the command, from core 1 - lock held
void endCommand(int result)
{
    if(!b.active || devTrans != b.trans) {
        return;
    }

    b.result = result;
    b.active = false;
    cvBus.notify_all();
}

// core 1: data to / from the Atari - wait till the emulator thread did it
bool devRequest(int type, const uint8_t* rd, uint8_t* wr, uint32_t len)
{
    std::unique_lock<std::mutex> lk(m);

    if(!b.active || devTrans != b.trans) {  // emulator gave up on this command already
        return false;
    }

    b.req = type;
    b.rd = rd;
    b.wr = wr;
    b.reqLen = len;
    b.reqDone = false;
    b.reqOk = false;
    cvBus.notify_all();

    uint32_t t = devTrans;
    cvDev.wait(lk, [t]() { return b.reqDone || !b.active || b.trans != t; });
    return b.reqDone && b.reqOk;
}

// core 1: is a command waiting? ACSI: 1st command byte, SCSI: selection
uint8_t gotCommand(void)
{
    std::unique_lock<std::mutex> lk(m);

    // core 1 waits for a new command while the current one was started and has no status yet - it gave up on it
    // (timeout from host, failed transfer) - the Atari would see no answer
    if(b.active && b.pos > 0 && b.req == REQ_NONE) {
        endCommand(CE_DEV_NO_RESPONSE);
    }

    if(!(b.active && b.pos == 0)) {     // nothing new? wait a moment, so the core 1 loop doesn't spin
        cvDev.wait_for(lk, std::chrono::milliseconds(2));
    }

    if(b.active && b.pos == 0) {
        devTrans = b.trans;
        return 1;
    }

    return 0;
}

uint8_t nextCmdByte(void)
{
    std::lock_guard<std::mutex> lk(m);

    if(!b.active || devTrans != b.trans || b.pos >= b.len) {   // the Atari sent fewer bytes than the device wants
        brStat = E_TimeOut;
        return 0;
    }

    brStat = E_OK;
    return b.bytes[b.pos++];
}

void dmaToAtari(const uint8_t* bfr, uint32_t cnt)
{
    brStat = devRequest(REQ_TO_ATARI, bfr, NULL, cnt) ? E_OK : E_TimeOut;
}

void dmaFromAtari(uint8_t* bfr, uint32_t cnt)
{
    brStat = devRequest(REQ_FROM_ATARI, NULL, bfr, cnt) ? E_OK : E_TimeOut;
}

// DMA write of cnt bytes starts - on SCSI the emulator has to switch the bus to DATA OUT and let the Atari run
void writeStart(uint32_t cnt)
{
    if(cnt == 0) {
        return;
    }

    brStat = devRequest(REQ_WRITE_START, NULL, NULL, cnt) ? E_OK : E_TimeOut;
}

void statusToAtari(uint8_t status)
{
    std::lock_guard<std::mutex> lk(m);
    brStat = E_OK;
    endCommand(status);
}

void busReset(void)
{
    std::lock_guard<std::mutex> lk(m);

    if(b.active && b.pos > 0) {         // command failed / not for us - no status
        endCommand(CE_DEV_NO_RESPONSE);
    }
}

int setMode(int newMode)
{
    int prev = curMode;
    curMode = newMode;
    return prev;
}

}   // namespace

//--------------------------------------------------------
// bridge.h - ACSI
void acsiPioConfigAll(void)                         {}
int acsiPioConfig(int newMode, bool force)          { (void) force; return setMode(newMode); }
void acsiResetBridge(void)                          { setMode(MODE_ACSI_FIRST); busReset(); }
uint8_t PIO_gotFirstCmdByte(void)                   { return gotCommand(); }
uint8_t PIO_writeFirst(void)                        { return nextCmdByte(); }
uint8_t acsiPIO_write(void)                         { return nextCmdByte(); }
void acsiStatusRead(uint8_t scsiStatusByte)         { statusToAtari(scsiStatusByte); }
void acsiDMA_write_startWithCount(uint32_t cnt)     { (void) cnt; }
uint8_t acsiDMA_write(void)                         { uint8_t v = 0; dmaFromAtari(&v, 1); return v; }
void acsiDMA_writeBlock(uint8_t* bfr, uint32_t cnt) { dmaFromAtari(bfr, cnt); }
void acsiDMA_read(uint8_t val)                      { dmaToAtari(&val, 1); }
void acsiDMA_readBlock(const uint8_t* bfr, uint32_t cnt) { dmaToAtari(bfr, cnt); }
void acsiDMA_read_waitForEnd(void)                  { brStat = E_OK; }
void acsiNeopixelOutput(uint32_t grb)               { (void) grb; }

//--------------------------------------------------------
// bridge.h - SCSI
void scsiPioConfigAll(void)                         {}
int scsiPioConfig(int newMode, bool force)          { (void) force; return setMode(newMode); }
void scsiResetBridge(void)                          { setMode(MODE_SCSI_SELECTION); busReset(); }
uint8_t scsiPIO_write(void)                         { return nextCmdByte(); }
void scsiStatusAndMsgRead(uint8_t scsiStatusByte)   { statusToAtari(scsiStatusByte); }
void scsiDMA_write_startWithCount(uint32_t cnt)     { writeStart(cnt); }
uint8_t scsiDMA_write(void)                         { uint8_t v = 0; dmaFromAtari(&v, 1); return v; }
void scsiDMA_writeBlock(uint8_t* bfr, uint32_t cnt) { dmaFromAtari(bfr, cnt); }
void scsiDMA_read(uint8_t val)                      { dmaToAtari(&val, 1); }
void scsiDMA_readBlock(const uint8_t* bfr, uint32_t cnt) { dmaToAtari(bfr, cnt); }
void scsiDMA_read_waitForEnd(void)                  { brStat = E_OK; }
void scsiNeopixelOutput(uint32_t grb)               { (void) grb; }
void scsiStartListening(void)                       {}

bool isAtnAsserted(void)                            { return false; }
uint8_t isSelectionHappening(void)                  { return gotCommand(); }

// SCSI selection - the ID if it's one of ours, 0xff otherwise (then no answer, as on the real bus)
uint8_t getSelectionByte(void)
{
    std::lock_guard<std::mutex> lk(m);
    brStat = E_OK;

    if(b.active && devTrans == b.trans && b.id < 8 && (settings.enabledIDs & (1 << b.id))) {
        return b.id;
    }

    endCommand(CE_DEV_NO_RESPONSE);
    return 0xff;
}

//--------------------------------------------------------
// ce_dev.h
extern "C" int ceDevStart(int interfaceType)
{
    if(started) {               // again (e.g. Hatari's HDC_Init() after a config change) - keep running
        return core1running ? 1 : 0;
    }
    started = true;

    bool acsi = (interfaceType == CE_DEV_IF_ACSI);
    hostGpioSetInput(PIN_VARIANT_STRAP, acsi);      // read by detectHwVariant() in setup()
    ceDevDefaultMacLastByte = acsi ? 1 : 2;

    std::thread([]() {
        hostSetCoreNum(0);
        setup();
        loop();
    }).detach();

    // wait till core 1 runs (it's started from setup()), at most 5 s
    for(int i=0; i<500 && !core1running; i++) {
        sleep_ms(10);
    }

    return core1running ? 1 : 0;
}

extern "C" int ceDevIsConnected(void)
{
    return connected ? 1 : 0;
}

extern "C" int ceDevIsConfigured(void)
{
    return (connected && ceDevConfigReceived) ? 1 : 0;
}

extern "C" uint8_t ceDevEnabledIds(void)
{
    return settings.enabledIDs;
}

// Serve the requests of core 1 till the status byte, timeout, or a pause for DATA OUT - lock held
static int serve(std::unique_lock<std::mutex>& lk, const CeDevDma* dma, int timeoutMs)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    while(b.active) {
        if(b.req != REQ_NONE) {         // serve the request of core 1 on this (emulator) thread, without the lock
            int req = b.req;
            const uint8_t* rd = b.rd;
            uint8_t* wr = b.wr;
            uint32_t reqLen = b.reqLen;

            lk.unlock();
            int ok = 0;
            if(req == REQ_TO_ATARI) {
                ok = (dma && dma->toAtari) ? dma->toAtari(dma->ctx, rd, reqLen) : 0;
            } else if(req == REQ_FROM_ATARI) {
                ok = (dma && dma->fromAtari) ? dma->fromAtari(dma->ctx, wr, reqLen) : 0;
            } else {                    // REQ_WRITE_START
                ok = (dma && dma->writeStart) ? dma->writeStart(dma->ctx, reqLen) : 1;
            }
            lk.lock();

            if(req == REQ_WRITE_START && !ok && b.active) {     // pause - the request stays, ceDevResume() acks it
                return CE_DEV_DATA_OUT;
            }

            b.req = REQ_NONE;
            b.reqOk = ok != 0;
            b.reqDone = true;
            cvDev.notify_all();
            continue;
        }

        if(cvBus.wait_until(lk, deadline) == std::cv_status::timeout && b.active && b.req == REQ_NONE) {
            b.active = false;           // core 1 gets false from a pending / next request
            b.result = CE_DEV_TIMEOUT;
            cvDev.notify_all();
        }
    }

    return b.result;
}

extern "C" int ceDevCommand(int id, const uint8_t* bytes, int len, const CeDevDma* dma, int timeoutMs)
{
    std::unique_lock<std::mutex> lk(m);

    if(!started || b.active || len <= 0 || len > (int) sizeof(b.bytes)) {
        return CE_DEV_BUSY;
    }

    b.trans++;
    b.id = (uint8_t) id;
    memcpy(b.bytes, bytes, len);
    b.len = len;
    b.pos = 0;
    b.req = REQ_NONE;
    b.result = CE_DEV_TIMEOUT;
    b.active = true;
    cvDev.notify_all();

    return serve(lk, dma, timeoutMs);
}

extern "C" int ceDevResume(const CeDevDma* dma, int timeoutMs)
{
    std::unique_lock<std::mutex> lk(m);

    if(!b.active || b.req != REQ_WRITE_START) {
        return b.active ? CE_DEV_BUSY : CE_DEV_NO_RESPONSE;
    }

    b.req = REQ_NONE;                   // the write start goes on
    b.reqOk = true;
    b.reqDone = true;
    cvDev.notify_all();

    return serve(lk, dma, timeoutMs);
}

extern "C" void ceDevAbort(void)
{
    std::lock_guard<std::mutex> lk(m);

    if(b.active) {                      // core 1 gets false from the pending / next request
        b.active = false;
        b.req = REQ_NONE;
        b.result = CE_DEV_NO_RESPONSE;
        cvDev.notify_all();
    }
}
