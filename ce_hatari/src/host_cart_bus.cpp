// The cartridge bus of ce_pico_cart on the host - replaces cart_bus.cpp (PIO + DMA) and zz_cart_ram.cpp, and is the
// ce_cart.h API for the emulator.
//
// On the Pico, PIO + DMA serve the window and log every served address into cartAddrRing, which core 1
// (cart_protocol.cpp, unchanged) reads. Here the emulator thread calls ceCartRead() for each bus read: ROM4 reads come
// from cartWindow, ROM3 reads (the command words) go into cartAddrRing. ROM4 reads are not logged - the parser skips them
// anyway, and the Atari copying the read data would overrun the ring.
#include <Arduino.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "defs.h"
#include "utils.h"
#include "cart_bus.h"
#include "cart_protocol.h"
#include "cart_test_image.h"
#include "../include/ce_cart.h"

extern volatile bool connected;
extern volatile bool core1running;
extern uint8_t ceDevDefaultMacLastByte;
extern volatile bool ceDevConfigReceived;
extern void (*hostWakeHook)(void);

void setup(void);
void loop(void);

uint16_t cartWindow[1][CART_WIN_WORDS];
uint32_t cartAddrRing[CART_ADDR_RING_ENTRIES];

namespace {

std::atomic<uint32_t> ringWrite{0};         // the next slot the emulator writes
uint32_t ringSeen = 0;                      // core 1: write position at its last look

std::mutex wakeLock;
std::condition_variable wakeCv;             // core 1 waits on it when there's nothing new
uint32_t wakeCount = 0;

bool started = false;

void wakeCore1(void)
{
    std::lock_guard<std::mutex> lk(wakeLock);
    wakeCount++;
    wakeCv.notify_all();
}

// the frame parser of the emulator side - only to know the token of the last complete frame (the reply to wait for)
struct {
    int state;
    uint16_t count, got;
    uint32_t token;
    bool pending;                           // a frame was sent, its reply not seen yet
    uint32_t pendingToken;
} fr;

void frameWord(uint16_t w)
{
    switch(fr.state) {
        case 0: fr.state = (w == PROTO_MAGIC1) ? 1 : 0; break;
        case 1: fr.state = (w == PROTO_MAGIC2) ? 2 : ((w == PROTO_MAGIC1) ? 1 : 0); break;
        case 2: fr.state = 3; break;                                    // cmd
        case 3: fr.token = ((uint32_t) w) << 16; fr.state = 4; break;
        case 4: fr.token |= w; fr.state = 5; break;
        case 5: fr.count = w; fr.got = 0; fr.state = w ? 6 : 7; break;
        case 6: if(++fr.got == fr.count) fr.state = 7; break;
        case 7:                                                         // checksum - complete
            fr.state = 0;
            fr.pending = true;
            fr.pendingToken = fr.token;
            break;
    }
}

void ringPush(uint32_t addr)
{
    uint32_t w = ringWrite.load();

    // slot still not read by core 1 (it zeroes each slot it read) - wait, as the real bus would lose the word
    while(__atomic_load_n(&cartAddrRing[w], __ATOMIC_ACQUIRE) != 0) {
        std::this_thread::yield();
    }

    __atomic_store_n(&cartAddrRing[w], addr, __ATOMIC_RELEASE);
    ringWrite.store((w + 1) & (CART_ADDR_RING_ENTRIES - 1));
    wakeCore1();
}

uint32_t replyToken(void)
{
    const uint16_t* block = &cartWindow[CART_WIN_ROM4][PROTO_BLOCK_OFFSET / 2];
    uint16_t hi = __atomic_load_n(&block[0], __ATOMIC_ACQUIRE);
    uint16_t lo = __atomic_load_n(&block[1], __ATOMIC_ACQUIRE);
    return ((uint32_t) hi << 16) | lo;
}

int waitMs(void)
{
    static int ms = -1;
    if(ms < 0) {
        const char* v = getenv("CE_CART_WAIT");
        ms = (v && *v) ? atoi(v) : 10000;
    }
    return ms;
}

// the Atari polls the reply token - let the device answer the last frame first
void syncReply(void)
{
    if(!fr.pending) {
        return;
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs());

    while(replyToken() != fr.pendingToken) {
        if(std::chrono::steady_clock::now() > deadline) {
            debug("ceCartRead: no reply to the frame with token %08X in %d ms\n", fr.pendingToken, waitMs());
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(50));
    }

    fr.pending = false;
}

}   // namespace

//--------------------------------------------------------
// cart_bus.h
bool cartBusInit(void)
{
    memset(cartAddrRing, 0, sizeof(cartAddrRing));
    ringWrite.store(0);
    hostWakeHook = wakeCore1;           // messages from core 0 wake core 1 too
    debug("cartBusInit: host emulation\n");
    return true;
}

void cartBusStop(void)
{
}

// core 1 calls this on every loop - when nothing new came, wait a moment (else core 1 spins a host CPU at 100 %)
uint32_t cartAddrRingWritePos(void)
{
    uint32_t w = ringWrite.load();

    if(w == ringSeen) {
        std::unique_lock<std::mutex> lk(wakeLock);
        uint32_t c = wakeCount;
        wakeCv.wait_for(lk, std::chrono::milliseconds(1), [c]() { return wakeCount != c; });
        w = ringWrite.load();
    }

    ringSeen = w;
    return w;
}

uint32_t cartWindowBase(int window)
{
    // ROM4: any 64 kB aligned value other than CART_ROM3_BASE - only ROM3 addresses go into the ring here
    return (window == CART_WIN_ROM3) ? CART_ROM3_BASE : 0x10000000;
}

// copied from cart_bus.cpp - keep in sync
void cartPutBytes(int window, uint32_t offset, const uint8_t* data, uint32_t len)
{
    uint16_t* dst = &cartWindow[window][offset / 2];

    for(uint32_t i=0; i<len; i += 2) {
        *dst++ = (((uint16_t) data[i]) << 8) | data[i + 1];
    }
}

uint16_t cartPatternWord(int window, uint32_t offset)
{
    uint16_t idx  = offset / 2;
    uint16_t rol7 = (uint16_t) ((idx << 7) | (idx >> 9));
    uint16_t salt = CART_TEST_SALT_ROM4;
    (void) window;

    return idx ^ rol7 ^ salt;
}

void cartBusFillTestImage(void)
{
    memset(cartWindow[CART_WIN_ROM4], 0, sizeof(cartWindow[CART_WIN_ROM4]));
    cartPutBytes(CART_WIN_ROM4, 0, cartTestImage, sizeof(cartTestImage));

    for(uint32_t offset = CART_TEST_PATTERN_START; offset < CART_TEST_PATTERN_END; offset += 2) {
        cartWindow[CART_WIN_ROM4][offset / 2] = cartPatternWord(CART_WIN_ROM4, offset);
    }
}

//--------------------------------------------------------
// ce_cart.h
extern "C" int ceCartStart(void)
{
    if(started) {
        return core1running ? 1 : 0;
    }
    started = true;

    ceDevDefaultMacLastByte = 3;        // own MAC: 02:ce:ee:00:00:03

    std::thread([]() {
        hostSetCoreNum(0);
        setup();
        loop();
    }).detach();

    for(int i=0; i<500 && !core1running; i++) {
        sleep_ms(10);
    }

    return core1running ? 1 : 0;
}

extern "C" int ceCartIsConnected(void)
{
    return connected ? 1 : 0;
}

extern "C" int ceCartIsConfigured(void)
{
    return (connected && ceDevConfigReceived) ? 1 : 0;
}

extern "C" uint16_t ceCartRead(uint32_t offset)
{
    offset &= 0x1ffff;

    if(offset >= 0x10000) {             // ROM3: the address is the command word
        uint16_t w = offset & 0xffff;
        frameWord(w);
        ringPush(CART_ROM3_BASE | w);
        return 0;
    }

    if((offset & 0xfffc) == PROTO_BLOCK_OFFSET) {   // the reply token
        syncReply();
    }

    return __atomic_load_n(&cartWindow[CART_WIN_ROM4][offset / 2], __ATOMIC_ACQUIRE);
}
