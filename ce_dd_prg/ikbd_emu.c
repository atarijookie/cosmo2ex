// vim: expandtab shiftwidth=4 tabstop=4
#include <mint/osbind.h>
#include <stdint.h>

#include "../libacsiscsi/acsi.h"
#include "../libacsiscsi/hdd_if.h"
#include "../libacsiscsi/cart.h"
#include "ikbd_emu.h"

// keep in sync with ce_pico_cart/cart_protocol.h (CART_IKBD_*)
#define IKBD_BLOCK      ((volatile uint16_t *) 0xFA3C00)
#define IKBD_MAGIC_HI   0x4345              // 'CE'
#define IKBD_MAGIC_LO   0x494B              // 'IK'
#define W_EPOCH         2
#define W_SEQ           3
#define W_MOUSE_X       4
#define W_MOUSE_Y       5
#define W_BUTTONS       6
#define W_JOY0          7
#define W_JOY1          8
#define W_KEY_COUNT     9
#define W_KEYS          10
#define IKBD_KEYS       128

#define KBDV_MOUSEVEC   4                   // longs of the Kbdvbase() struct
#define KBDV_JOYVEC     6

// ikbd_emu_asm.s - call the vector with interrupts up to IPL 6 (the ACIA one - a real IKBD packet can't come in the
// middle), all registers kept
void ikbdCallPacketVec(void *vec, uint8_t *packet);                  // a0 = packet
void ikbdCallKbdVec(void *vec, uint16_t scancode, void *iorec);      // d0 = scancode, a0 = keyboard iorec
uint16_t ikbdIplHigh(void);                                         // IPL 6, returns the old SR
void ikbdIplRestore(uint16_t sr);

void clearCache030(void);
uint8_t acsiNeedsCacheFlush(void);

uint8_t ikbdEmuEnabled;

static uint8_t   onCart;                    // CE_DD talks to the cartridge - the block is there
static uint32_t *kbdv;                      // Kbdvbase() - the vectors are read at every use: GEM sets mousevec later
static uint8_t   hasKbdvec;                 // TOS 2.00+ / EmuTOS
static void     *kbdIorec;                  // Iorec(1)
static uint8_t   flushCache;

// TOS 1.x keys - what the ACIA interrupt of TOS does with a key byte, done here (TOS 1.x has no kbdvec to call)
typedef struct {
    uint8_t *ibuf;
    int16_t  ibufsiz;
    volatile int16_t ibufhd;
    volatile int16_t ibuftl;
    int16_t  ibuflow;
    int16_t  ibufhi;
} TIorec;

typedef struct {
    uint8_t *unshift;
    uint8_t *shift;
    uint8_t *caps;
} TKeytab;

#define CONTERM         ((volatile uint8_t  *) 0x484)
#define CONTERM_REPEAT  0x02

#define KS_RSHIFT       0x01                // kbshift bits
#define KS_LSHIFT       0x02
#define KS_CTRL         0x04
#define KS_ALT          0x08
#define KS_CAPS         0x10

static volatile uint8_t *kbshift;           // TOS' shift state byte
static TKeytab *keytab;                     // Keytbl() - its pointers read at every key: a program may change them
static uint8_t  repeatDelay, repeatRate;    // Kbrate(), in 50 Hz ticks
static uint8_t  repeatScan;                 // key held down for repeat, 0 = none
static uint32_t repeatEntry;                // its buffer entry
static uint32_t repeatAt;                   // HZ_200 of the next repeat

static void tos1Init(void);
static void tos1Key(uint8_t key);
static void tos1Repeat(void);

static uint8_t   synced;                    // the values below are the base - only changes since them are sent
static uint16_t  epoch, lastX, lastY, lastButtons, lastJoy0, lastJoy1, keyRead;
static uint8_t   packet[4];

void ikbdEmuInit(void)
{
    if(hdIf.cmdIntern != (THddIfCmd) cart_cmd) {        // ACSI / SCSI device - it has its own IKBD connection
        return;
    }

    kbdv     = (uint32_t *) Kbdvbase();
    kbdIorec = (void *) Iorec(1);

    uint32_t *sysbase = *((uint32_t **) 0x4f2);
    uint32_t *osBeg   = (uint32_t *) sysbase[2];        // os_beg - the ROM header, also for a TOS loaded to RAM
    uint16_t  tos     = (uint16_t) (osBeg[0] & 0xffff); // os_version
    uint8_t   emutos  = (osBeg[0x2c / 4] == 0x45544f53UL); // p_rsv2 = 'ETOS'
    hasKbdvec = (tos >= 0x0200) || emutos;              // as FreeMiNT (keyboard.c)

    if(!hasKbdvec) {                                    // TOS 1.x - the keys are translated here
        kbshift = (tos >= 0x0102) ? *((volatile uint8_t **) (sysbase + 9)) : (volatile uint8_t *) 0xe1b;  // p_kbshift (+$24)
        tos1Init();
    }

    flushCache = acsiNeedsCacheFlush();
    onCart     = 1;
}

static void sendMouse(int16_t dx, int16_t dy, uint8_t buttons)
{
    void *vec = (void *) kbdv[KBDV_MOUSEVEC];

    do {                                                // at least one packet - also for a button change only
        int16_t x = (dx > 127) ? 127 : ((dx < -128) ? -128 : dx);
        int16_t y = (dy > 127) ? 127 : ((dy < -128) ? -128 : dy);

        packet[0] = 0xF8 | buttons;
        packet[1] = (uint8_t) x;
        packet[2] = (uint8_t) y;
        ikbdCallPacketVec(vec, packet);

        dx -= x;
        dy -= y;
    } while(dx != 0 || dy != 0);
}

void ikbdEmuVbl(void)
{
    if(!onCart) {
        return;
    }

    if(!ikbdEmuEnabled) {
        synced     = 0;                                 // when enabled again: start from what is there then
        repeatScan = 0;
        return;
    }

    if(!hasKbdvec) {
        tos1Repeat();                                   // a held key - also when the block can't be read now
    }

    if(flushCache) {                                    // 030: the Pico changes ROM4 behind the cache
        clearCache030();
    }

    volatile uint16_t *b = IKBD_BLOCK;
    if(b[0] != IKBD_MAGIC_HI || b[1] != IKBD_MAGIC_LO) {    // older firmware without the block
        synced = 0;
        return;
    }

    uint16_t seq = b[W_SEQ];
    if(seq & 1) {                                       // the Pico is just changing it - next VBL
        return;
    }

    uint16_t ep      = b[W_EPOCH];
    uint16_t x       = b[W_MOUSE_X];
    uint16_t y       = b[W_MOUSE_Y];
    uint8_t  buttons = b[W_BUTTONS] & 3;
    uint16_t joy0    = b[W_JOY0] & 0xff;
    uint16_t joy1    = b[W_JOY1] & 0xff;
    uint16_t keys    = b[W_KEY_COUNT];

    if(b[W_SEQ] != seq) {                               // changed while reading - next VBL
        return;
    }

    if(!synced || ep != epoch) {                        // just enabled, or the Pico restarted - take this as the base
        epoch       = ep;
        lastX       = x;
        lastY       = y;
        lastButtons = buttons;
        lastJoy0    = joy0;
        lastJoy1    = joy1;
        keyRead     = keys;
        synced      = 1;
        return;
    }

    // keys - make and break codes in order
    if((uint16_t) (keys - keyRead) > IKBD_KEYS) {       // more than the ring holds - they're lost, go on from now
        keyRead = keys;
    }

    while(keyRead != keys) {
        uint8_t key = b[W_KEYS + (keyRead % IKBD_KEYS)] & 0xff;
        keyRead++;

        if(hasKbdvec) {
            void *vec = (void *) kbdv[-1];              // kbdvec - the long before Kbdvbase()
            if(vec) {
                ikbdCallKbdVec(vec, key, kbdIorec);
            }
        } else {
            tos1Key(key);
        }
    }

    // mouse - the movement since the last read, buttons
    int16_t dx = (int16_t) (x - lastX);
    int16_t dy = (int16_t) (y - lastY);

    if(dx != 0 || dy != 0 || buttons != lastButtons) {
        sendMouse(dx, dy, buttons);
        lastX       = x;
        lastY       = y;
        lastButtons = buttons;
    }

    // joysticks - the packet TOS hands to joyvec: header, joystick 0, joystick 1
    if(joy0 != lastJoy0 || joy1 != lastJoy1) {
        packet[0] = (joy1 != lastJoy1) ? 0xFF : 0xFE;
        packet[1] = joy0;
        packet[2] = joy1;
        ikbdCallPacketVec((void *) kbdv[KBDV_JOYVEC], packet);
        lastJoy0 = joy0;
        lastJoy1 = joy1;
    }
}

//--------------------------------------------------------------------------------------------------------------------
// TOS 1.x keys. Rules as TOS (and FreeMiNT's ikbd_scan() for TOS 1.x) apply them:
//  - modifiers (shift, control, alternate, caps lock) only change the kbshift byte, nothing goes to the buffer
//  - ASCII from the Keytbl() tables: shift table with shift, caps table with caps lock, else unshift
//  - Alternate: no ASCII (TOS 1.x has no Alt tables), 1 ... = (0x02 - 0x0d) get scancode + 0x76
//  - Control: ASCII & 0x1f, left / right arrow and Clr/Home get scancodes 0x73 / 0x74 / 0x77
//  - shift + F1 - F10: scancode + 0x19 (F11 - F20)
//  - the buffer entry: shift state, scancode, 0, ASCII (Bconin() drops the shift state unless conterm bit 3 is set)
//  - held key repeats after Kbrate() delay at its rate, when conterm bit 1 is set
// Not done: key click, Alt + arrows as mouse, Ctrl-Alt-Del, Alt-Help, the national Alt keys of some TOS 1.x versions.

static void tos1Init(void)
{
    keytab = (TKeytab *) Keytbl((void *) -1, (void *) -1, (void *) -1);

    uint16_t rate = (uint16_t) Kbrate(-1, -1);          // high: initial delay, low: repeat rate
    repeatDelay = rate >> 8;
    repeatRate  = rate & 0xff;
    if(repeatDelay == 0) repeatDelay = 15;
    if(repeatRate  == 0) repeatRate  = 2;
}

// put one entry into the keyboard buffer, as TOS does in its interrupt (IPL 6 - the real keyboard can't come between)
static void putKey(uint32_t entry)
{
    TIorec *io = (TIorec *) kbdIorec;

    uint16_t sr = ikbdIplHigh();

    int16_t tail = io->ibuftl + 4;
    if(tail >= io->ibufsiz) {
        tail = 0;
    }

    if(tail != io->ibufhd) {                            // full: dropped, as TOS does
        *((uint32_t *) (io->ibuf + tail)) = entry;
        io->ibuftl = tail;
    }

    ikbdIplRestore(sr);
}

static void changeShift(uint8_t bits, uint8_t make)
{
    uint16_t sr = ikbdIplHigh();
    if(make) {
        *kbshift |= bits;
    } else {
        *kbshift &= ~bits;
    }
    ikbdIplRestore(sr);
}

static void tos1Key(uint8_t key)
{
    uint8_t make = (key & 0x80) == 0;
    uint8_t scan = key & 0x7f;

    switch(scan) {                                      // modifiers
        case 0x2a:  changeShift(KS_LSHIFT, make); return;
        case 0x36:  changeShift(KS_RSHIFT, make); return;
        case 0x1d:  changeShift(KS_CTRL,   make); return;
        case 0x38:  changeShift(KS_ALT,    make); return;
        case 0x3a:
            if(make) {                                  // caps lock toggles on press
                uint16_t sr = ikbdIplHigh();
                *kbshift ^= KS_CAPS;
                ikbdIplRestore(sr);
            }
            return;
    }

    if(!make) {
        if(scan == repeatScan) {                        // the held key released - no more repeats
            repeatScan = 0;
        }
        return;
    }

    uint8_t shift = *kbshift;
    uint8_t *table;

    if(shift & (KS_LSHIFT | KS_RSHIFT)) {
        table = keytab->shift;
    } else if(shift & KS_CAPS) {
        table = keytab->caps;
    } else {
        table = keytab->unshift;
    }

    uint8_t ascii = table ? table[scan] : 0;
    uint8_t outScan = scan;

    if(shift & KS_ALT) {
        ascii = 0;
        if(scan >= 0x02 && scan <= 0x0d) {
            outScan = scan + 0x76;
        }
    }

    if(shift & KS_CTRL) {
        ascii &= 0x1f;
        if(scan == 0x4b)        outScan = 0x73;
        else if(scan == 0x4d)   outScan = 0x74;
        else if(scan == 0x47)   outScan = 0x77;
    }

    if((shift & (KS_LSHIFT | KS_RSHIFT)) && scan >= 0x3b && scan <= 0x44) {
        outScan = scan + 0x19;
    }

    uint32_t entry = (((uint32_t) shift) << 24) | (((uint32_t) outScan) << 16) | ascii;
    putKey(entry);

    repeatScan  = scan;                                 // this one repeats while held
    repeatEntry = entry;
    repeatAt    = *HZ_200 + 4 * (uint32_t) repeatDelay;
}

static void tos1Repeat(void)
{
    if(!repeatScan) {
        return;
    }

    if(!(*CONTERM & CONTERM_REPEAT)) {                  // repeat switched off
        return;
    }

    uint32_t now = *HZ_200;
    if((int32_t) (now - repeatAt) < 0) {
        return;
    }

    putKey(repeatEntry);
    repeatAt = now + 4 * (uint32_t) repeatRate;
}
