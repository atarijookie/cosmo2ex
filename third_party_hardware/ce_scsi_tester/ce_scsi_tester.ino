/*
    ce_scsi_tester - SCSI initiator test tool: a BlueSCSI v2 board with a plain Raspberry Pi Pico (or Pico W / Pico 2)
    takes the place of the Atari and tests a SCSI device (made for the Cosmo2ex SCSI HDD boards) - bus scan, speed test,
    read / write reliability test with the same CE test commands as test 1 of ce_tests (TEST_READ / TEST_WRITE).
    Menu and results on the USB serial port of the Pico. See readme.md (jumpers!).

    Written for this project - only the pinout and the electrical behaviour come from the BlueSCSI v2 schematic
    (hardware/Desktop_50_Pin, 2023.09a and newer layout), no code of the BlueSCSI firmware.

    2 builds (keep in sync with FQBN_SCSI_TESTER* in firmware/compile.sh):

    pico module on the BlueSCSI    Board (Tools menu)     CPU Speed   output file
    Pico / Pico W                  Raspberry Pi Pico      133 MHz     ce_scsi_tester_BLUESCSI-PICO.uf2
    Pico 2 / Pico 2 W              Raspberry Pi Pico 2    150 MHz     ce_scsi_tester_BLUESCSI-PICO2.uf2

    - core: arduino-pico 5.4.2 (Earle F. Philhower)
    - Tools menu: Optimize: -O2, USB Stack: Pico SDK, the rest default
*/

#include <Arduino.h>
#include "hardware/gpio.h"
#include "hardware/clocks.h"
#include "hardware/structs/sio.h"
#include "tester.h"

#if defined(PICO_RP2350)
    #define TESTER_TYPE "BLUESCSI-PICO2"
#else
    #define TESTER_TYPE "BLUESCSI-PICO"
#endif

// identity - firmware/compile.sh names the output file by the type
__attribute__((used)) static const char fwId[] = "CEFWID:dev=TOOL;type=" TESTER_TYPE ";";

#define TESTER_VERSION  "2026-12-06"

//---------------------------------------------------------------------------------------------------------------------
// BlueSCSI v2 pins (2023.09a+ layout) in initiator mode. Bus lines are active low; all the GPIOs see the bus level
// (non-inverting LVT245 / LVT125 buffers): GPIO L = line asserted.
//
// Jumpers for initiator mode: J10 in the 'Initiator' position (GP18 reads C/D instead of SEL), J11 'Initiator' closed
// (connects the ACK driver to the bus). BSY out (GP27) stays H: L would enable the target-mode drivers of I/O, C/D, MSG
// and REQ and disable the initiator-mode input buffers.

#define PIN_DB0         0           // DB0..DB7 on GP0..GP7
#define PIN_DBP         8           // parity
#define PIN_DATA_DIR    9           // H: the Pico drives the data bus, L: the bus drives the Pico
#define PIN_CD_IN       18          // C/D in (J10 = Initiator)
#define PIN_REQ_IN      19          // REQ in
#define PIN_BSY_IN      20          // BSY in
#define PIN_SEL_OUT     21          // L: SEL asserted (enables an open-drain buffer); bus RST pulls it L through 1k too
#define PIN_IO_IN       22          // I/O in
#define PIN_ACK_OUT     26          // L: ACK asserted (through J11)
#define PIN_BSY_OUT     27          // keep H, see above
#define PIN_MSG_IN      28          // MSG in

#define DATA_MASK       0x1FFu
#define DBP_MASK        (1u << PIN_DBP)
#define DIR_MASK        (1u << PIN_DATA_DIR)
#define CD_MASK         (1u << PIN_CD_IN)
#define REQ_MASK        (1u << PIN_REQ_IN)
#define BSY_MASK        (1u << PIN_BSY_IN)
#define SEL_MASK        (1u << PIN_SEL_OUT)
#define IO_MASK         (1u << PIN_IO_IN)
#define ACK_MASK        (1u << PIN_ACK_OUT)
#define MSG_MASK        (1u << PIN_MSG_IN)

#define INITIATOR_ID    7

// phases: bit 0 = I/O, bit 1 = C/D, bit 2 = MSG (asserted = 1)
#define PH_DATA_OUT     0
#define PH_DATA_IN      1
#define PH_COMMAND      2
#define PH_STATUS       3
#define PH_MSG_OUT      6
#define PH_MSG_IN       7
#define PH_NONE         0xff

// CE test commands (ce_cores/hdd/translated/gemdos.h), sent as the 12-byte group 5 CDB the TT sends (ICD form without
// the 0x1F byte, the target adds it back)
#define HOSTMOD_TRANSLATED_DISK 0x03
#define TEST_READ       0x90
#define TEST_WRITE      0x91
#define STATUS_E_CRC    0xFC        // TEST_WRITE: the host found a data mismatch

#define MAX_BYTES       (254 * 512) // ACSI_MAX_TRANSFER_SIZE_BYTES of the host

#define TMIN(a, b)       ((a) < (b) ? (a) : (b))

// errors of a command
enum { E_NONE = 0, E_SEL_BUSY, E_SEL_TIMEOUT, E_TIMEOUT, E_BUS_FREE, E_BAD_PHASE };

static const char* errName(int e)
{
    switch(e) {
        case E_NONE:        return "ok";
        case E_SEL_BUSY:    return "bus busy before selection (BSY held)";
        case E_SEL_TIMEOUT: return "selection timeout (no BSY)";
        case E_TIMEOUT:     return "timeout waiting for REQ / REQ release";
        case E_BUS_FREE:    return "unexpected bus free (BSY released)";
        case E_BAD_PHASE:   return "invalid phase";
        default:            return "?";
    }
}

static const char* phaseName(uint8_t p)
{
    switch(p) {
        case PH_DATA_OUT:   return "DATA OUT";
        case PH_DATA_IN:    return "DATA IN";
        case PH_COMMAND:    return "COMMAND";
        case PH_STATUS:     return "STATUS";
        case PH_MSG_OUT:    return "MSG OUT";
        case PH_MSG_IN:     return "MSG IN";
        case PH_NONE:       return "-";
        default:            return "reserved";
    }
}

static uint32_t outTable[256];      // byte -> GPIO 0..8 levels (inverted data + parity)
static uint32_t deskewCycles;       // ~100 ns: data valid before ACK
static uint8_t  buffer[MAX_BYTES];  // one buffer for both directions (2 would not fit the RP2040)
static uint8_t  targetId = 1;
static bool     verbose  = true;    // print each failure

//---------------------------------------------------------------------------------------------------------------------
// bus primitives

static inline bool asserted(uint32_t v, uint32_t mask) { return (v & mask) == 0; }

static inline uint8_t phaseOf(uint32_t v)
{
    return (asserted(v, IO_MASK) ? 1 : 0) | (asserted(v, CD_MASK) ? 2 : 0) | (asserted(v, MSG_MASK) ? 4 : 0);
}

static inline bool timedOut(uint32_t deadline) { return (int32_t) (time_us_32() - deadline) > 0; }

static void __not_in_flash_func(setDataIn)(void)
{
    sio_hw->gpio_oe_clr = DATA_MASK;    // the Pico stops driving first, then the transceivers turn towards it
    sio_hw->gpio_clr    = DIR_MASK;
}

static void __not_in_flash_func(setDataOut)(void)
{
    sio_hw->gpio_set    = DIR_MASK;     // transceivers towards the bus first (the pins float H meanwhile), then drive
    sio_hw->gpio_oe_set = DATA_MASK;
}

static inline void putData(uint8_t d)
{
    sio_hw->gpio_togl = (sio_hw->gpio_out ^ outTable[d]) & DATA_MASK;
}

// receive bytes while the target stays in this phase - DATA IN, STATUS, MSG IN; returns the count of bytes received
static uint32_t __not_in_flash_func(recvBytes)(uint8_t* buf, uint32_t max, uint8_t phase, bool stopAtMax, uint32_t deadline,
                                               uint32_t* parityErrors, int* err)
{
    setDataIn();
    uint32_t n = 0;

    while(true) {
        uint32_t v;
        while(true) {                                   // wait for REQ
            v = sio_hw->gpio_in;
            if(asserted(v, REQ_MASK)) break;
            if(!asserted(v, BSY_MASK)) { *err = E_BUS_FREE; return n; }
            if(timedOut(deadline))     { *err = E_TIMEOUT;  return n; }
        }

        if(phaseOf(v) != phase) {                       // phase changed - REQ left for the caller
            return n;
        }

        v = sio_hw->gpio_in;                            // the data was set up before REQ, sample once more
        uint8_t d = (uint8_t) ~v;
        uint32_t parityAsserted = asserted(v, DBP_MASK) ? 1 : 0;
        if(((__builtin_popcount(d) + parityAsserted) & 1) == 0) {      // odd parity
            (*parityErrors)++;
        }

        if(n < max) buf[n] = d;
        n++;

        sio_hw->gpio_clr = ACK_MASK;                    // ACK
        while(asserted(sio_hw->gpio_in, REQ_MASK)) {    // wait for REQ release
            if(timedOut(deadline)) { sio_hw->gpio_set = ACK_MASK; *err = E_TIMEOUT; return n; }
        }
        sio_hw->gpio_set = ACK_MASK;

        if(stopAtMax && n >= max) return n;
    }
}

// send bytes while the target stays in this phase - COMMAND, DATA OUT, MSG OUT; zeros past len; returns the count sent
static uint32_t __not_in_flash_func(sendBytes)(const uint8_t* buf, uint32_t len, uint8_t phase, bool stopAtLen, uint32_t deadline,
                                               int* err)
{
    uint32_t n = 0;
    bool driving = false;

    while(true) {
        uint32_t v;
        while(true) {                                   // wait for REQ
            v = sio_hw->gpio_in;
            if(asserted(v, REQ_MASK)) break;
            if(!asserted(v, BSY_MASK)) { setDataIn(); *err = E_BUS_FREE; return n; }
            if(timedOut(deadline))     { setDataIn(); *err = E_TIMEOUT;  return n; }
        }

        if(phaseOf(v) != phase) {                       // phase changed - REQ left for the caller
            setDataIn();
            return n;
        }

        putData(n < len ? buf[n] : 0);
        if(!driving) { setDataOut(); driving = true; }
        busy_wait_at_least_cycles(deskewCycles);        // data valid before ACK

        sio_hw->gpio_clr = ACK_MASK;                    // ACK
        while(asserted(sio_hw->gpio_in, REQ_MASK)) {    // wait for REQ release
            if(timedOut(deadline)) { sio_hw->gpio_set = ACK_MASK; setDataIn(); *err = E_TIMEOUT; return n; }
        }
        sio_hw->gpio_set = ACK_MASK;
        n++;

        if(n >= len) {                                  // the expected end - off the bus before the target turns it
            setDataIn();
            driving = false;
            if(stopAtLen) return n;
        }
    }
}

static int selectTarget(uint8_t id)
{
    uint32_t deadline = time_us_32() + 200000;
    while(asserted(sio_hw->gpio_in, BSY_MASK)) {        // bus free?
        if(timedOut(deadline)) return E_SEL_BUSY;
    }

    putData((uint8_t) ((1 << id) | (1 << INITIATOR_ID)));
    setDataOut();
    busy_wait_us(2);                                    // bus settle (no arbitration - SCSI-1 style, as the TT)

    sio_hw->gpio_clr = SEL_MASK;                        // SEL

    deadline = time_us_32() + 250000;                   // selection timeout
    while(!asserted(sio_hw->gpio_in, BSY_MASK)) {
        if(timedOut(deadline)) {
            setDataIn();
            sio_hw->gpio_set = SEL_MASK;
            return E_SEL_TIMEOUT;
        }
    }

    busy_wait_at_least_cycles(deskewCycles);
    setDataIn();
    sio_hw->gpio_set = SEL_MASK;
    return E_NONE;
}

// get the bus free after a failed command: answer whatever the target wants (dummy bytes) until it releases BSY
static bool drainBus(uint32_t timeoutUs, uint32_t* drained)
{
    static const uint8_t zero = 0;
    uint8_t dummy;
    uint32_t pe = 0;
    uint32_t deadline = time_us_32() + timeoutUs;
    *drained = 0;

    while(true) {
        uint32_t v = sio_hw->gpio_in;
        if(!asserted(v, BSY_MASK)) {
            setDataIn();
            return true;
        }
        if(timedOut(deadline)) {
            setDataIn();
            return false;
        }
        if(asserted(v, REQ_MASK)) {
            int e = E_NONE;
            uint8_t ph = phaseOf(v);
            if(ph & 1) recvBytes(&dummy, 1, ph, true, deadline, &pe, &e);
            else       sendBytes(&zero, 1, ph, true, deadline, &e);
            (*drained)++;
        }
    }
}

//---------------------------------------------------------------------------------------------------------------------
// one command



static bool scsiRun(Xfer& x)
{
    x.err = E_NONE; x.errPhase = PH_NONE; x.errPhaseBytes = 0; x.firstPhase = PH_NONE;
    x.cmdSent = x.inCount = x.outCount = x.parityErrors = x.drained = 0;
    x.status = -1; x.msg = -1; x.busStuck = false; x.trCount = 0;

    uint32_t start = time_us_32();
    x.err = selectTarget(x.id);
    if(x.err != E_NONE) {
        x.timeUs = time_us_32() - start;
        return false;
    }

    uint32_t deadline = start + x.timeoutUs;
    uint8_t  lastPhase = PH_NONE;

    while(true) {
        uint32_t v;
        while(true) {                                   // wait for REQ or bus free
            v = sio_hw->gpio_in;
            if(!asserted(v, BSY_MASK)) {                // bus free
                if(x.status < 0 || x.msg < 0) {
                    x.err = E_BUS_FREE;
                    x.errPhase = lastPhase;
                }
                goto done;
            }
            if(asserted(v, REQ_MASK)) break;
            if(timedOut(deadline)) {
                x.err = E_TIMEOUT;
                x.errPhase = lastPhase;
                goto done;
            }
        }

        uint8_t ph = phaseOf(v);
        if(x.firstPhase == PH_NONE) x.firstPhase = ph;
        lastPhase = ph;

        uint8_t tr = 0xff;
        if(x.trCount < TRACE_MAX) {
            tr = x.trCount++;
            x.trPhase[tr] = ph; x.trRaw[tr] = v; x.trBytes[tr] = 0; x.trFirst[tr] = (uint8_t) ~v;
        }

        int e = E_NONE;
        uint32_t n = 0;
        uint8_t b;

        switch(ph) {
            case PH_COMMAND:
                n = sendBytes(x.cdb + TMIN(x.cmdSent, (uint32_t) x.cdbLen), x.cmdSent < x.cdbLen ? x.cdbLen - x.cmdSent : 0,
                              ph, false, deadline, &e);
                x.cmdSent += n;
                break;

            case PH_DATA_IN:
                n = recvBytes(x.inBuf + TMIN(x.inCount, x.inMax), x.inCount < x.inMax ? x.inMax - x.inCount : 0,
                              ph, false, deadline, &x.parityErrors, &e);
                x.inCount += n;
                break;

            case PH_DATA_OUT:
                n = sendBytes(x.outBuf + TMIN(x.outCount, x.outLen), x.outCount < x.outLen ? x.outLen - x.outCount : 0,
                              ph, false, deadline, &e);
                x.outCount += n;
                break;

            case PH_STATUS:
                n = recvBytes(&b, 1, ph, true, deadline, &x.parityErrors, &e);
                if(n) x.status = b;
                break;

            case PH_MSG_IN:
                n = recvBytes(&b, 1, ph, true, deadline, &x.parityErrors, &e);
                if(n) x.msg = b;
                break;

            case PH_MSG_OUT: {                          // we never assert ATN, but just in case: NOP
                static const uint8_t nop = 0x08;
                n = sendBytes(&nop, 1, ph, true, deadline, &e);
                break;
            }

            default:
                x.err = E_BAD_PHASE;
                x.errPhase = ph;
                goto done;
        }

        if(tr != 0xff) x.trBytes[tr] = n;

        if(e != E_NONE) {
            x.err = e;
            x.errPhase = ph;
            x.errPhaseBytes = n;
            goto done;
        }
    }

done:
    x.timeUs = time_us_32() - start;

    if(x.err != E_NONE && asserted(sio_hw->gpio_in, BSY_MASK)) {
        x.busStuck = !drainBus(3000000, &x.drained);
    }
    setDataIn();
    return x.err == E_NONE;
}

static void printTrace(const Xfer& x)
{
    Serial.printf("    trace:");
    for(uint8_t i = 0; i < x.trCount; i++) {
        uint32_t v = x.trRaw[i];
        Serial.printf(" %s %lu", phaseName(x.trPhase[i]), (unsigned long) x.trBytes[i]);
        if(x.trPhase[i] == PH_STATUS || x.trPhase[i] == PH_MSG_IN || x.trBytes[i] == 0) {
            Serial.printf(" (%02X, M%d C%d I%d)", x.trFirst[i], asserted(v, MSG_MASK), asserted(v, CD_MASK), asserted(v, IO_MASK));
        }
        Serial.printf(" |");
    }
    Serial.printf(" status %d msg %d\r\n", x.status, x.msg);
}

static void printXferError(const Xfer& x)
{
    Serial.printf("    %s", errName(x.err));
    if(x.err == E_TIMEOUT || x.err == E_BUS_FREE || x.err == E_BAD_PHASE) {
        Serial.printf(" in %s", phaseName(x.errPhase));
        if(x.errPhase == PH_DATA_IN)  Serial.printf(" after %lu bytes", (unsigned long) x.inCount);
        if(x.errPhase == PH_DATA_OUT) Serial.printf(" after %lu bytes", (unsigned long) x.outCount);
        if(x.errPhase == PH_COMMAND)  Serial.printf(" after %lu cmd bytes", (unsigned long) x.cmdSent);
    }
    Serial.printf("\r\n");
    printTrace(x);

    if(x.firstPhase == PH_DATA_OUT && x.cmdSent == 0) {
        Serial.printf("    first phase after selection was DATA OUT, not COMMAND - C/D never seen asserted: J10 in 'Target'?\r\n");
    }
    if(x.err == E_TIMEOUT && x.errPhase == PH_COMMAND && x.cmdSent == 0) {
        Serial.printf("    the target never took the 1st command byte - ACK not reaching the bus: J11 open?\r\n");
    }
    if(x.drained) {
        Serial.printf("    drained %lu bytes to get the bus free\r\n", (unsigned long) x.drained);
    }
    if(x.busStuck) {
        Serial.printf("    BUS STUCK: BSY still held after 3 s - reset / power cycle the target\r\n");
    }
}

//---------------------------------------------------------------------------------------------------------------------
// CE test commands

static void ceCdb(uint8_t* cdb, uint8_t cmd, uint32_t byteCount, uint16_t xorVal)
{
    cdb[0]  = 0xA0;                     // group 5 - 12 bytes; the TT sends ICD 0x1F 0xA0 ... without the 0x1F
    cdb[1]  = 'C';
    cdb[2]  = 'E';
    cdb[3]  = HOSTMOD_TRANSLATED_DISK;
    cdb[4]  = cmd;
    cdb[5]  = (uint8_t) (byteCount >> 16);
    cdb[6]  = (uint8_t) (byteCount >>  8);
    cdb[7]  = (uint8_t) (byteCount      );
    cdb[8]  = (uint8_t) (xorVal >> 8);
    cdb[9]  = (uint8_t) (xorVal     );
    cdb[10] = 0;
    cdb[11] = 0;
}

static void fillPattern(uint8_t* buf, uint32_t byteCount, uint16_t xorVal)
{
    uint16_t counter = 0;
    for(uint32_t i = 0; i < byteCount; i += 2) {
        uint16_t w = counter++ ^ xorVal;
        buf[i] = (uint8_t) (w >> 8);
        if(i + 1 < byteCount) buf[i + 1] = (uint8_t) w;
    }
}

static inline uint8_t patternByte(uint32_t i, uint16_t xorVal)
{
    uint16_t w = ((uint16_t) (i >> 1)) ^ xorVal;
    return (i & 1) ? (uint8_t) w : (uint8_t) (w >> 8);
}

// statistics of a test run
struct Stats {
    uint32_t ops, ok, selFail, timeout, busFree, dataBad, statusBad, shortXfer, parityOnly, stuck;
    uint32_t parityErrors;              // all parity errors seen on DATA IN
    uint32_t bitTo1[8], bitTo0[8];      // read data: bit read as 1 (asserted) where 0 expected, and the other way
    uint64_t bytes;
};

static Stats st;

static void statsClear(void) { memset(&st, 0, sizeof(st)); }

// one CE test command; returns the char for the progress line
static char ceTestOp(bool readNotWrite, uint32_t byteCount, uint16_t xorVal, uint32_t opNo)
{
    uint8_t cdb[12];
    ceCdb(cdb, readNotWrite ? TEST_READ : TEST_WRITE, byteCount, xorVal);

    Xfer x;
    x.id = targetId; x.cdb = cdb; x.cdbLen = 12; x.timeoutUs = 5000000;

    if(readNotWrite) {
        memset(buffer, 0, TMIN(byteCount, (uint32_t) 16));      // not the old data by accident
        x.inBuf = buffer; x.inMax = byteCount; x.outBuf = NULL; x.outLen = 0;
    } else {
        fillPattern(buffer, byteCount, xorVal);
        x.inBuf = NULL; x.inMax = 0; x.outBuf = buffer; x.outLen = byteCount;
    }

    bool good = scsiRun(x);
    st.ops++;
    st.parityErrors += x.parityErrors;
    if(x.busStuck) st.stuck++;

    const char* what = readNotWrite ? "READ " : "WRITE";
    char res = '*';

    if(!good) {
        switch(x.err) {
            case E_SEL_BUSY:
            case E_SEL_TIMEOUT: st.selFail++; res = 'S'; break;
            case E_TIMEOUT:     st.timeout++; res = '_'; break;
            default:            st.busFree++; res = 'f'; break;
        }
        if(verbose) {
            Serial.printf("\r\n  #%lu %s %lu B xor %04X:\r\n", (unsigned long) opNo, what, (unsigned long) byteCount, xorVal);
            printXferError(x);
        }
        return res;
    }

    if(readNotWrite) {
        uint32_t bad = 0, firstBad = 0;
        uint8_t  firstGot = 0, firstExp = 0;
        uint32_t cmpLen = TMIN(x.inCount, byteCount);

        for(uint32_t i = 0; i < cmpLen; i++) {
            uint8_t exp = patternByte(i, xorVal);
            uint8_t got = buffer[i];
            if(got != exp) {
                if(bad == 0) { firstBad = i; firstGot = got; firstExp = exp; }
                bad++;
                uint8_t diff = got ^ exp;
                for(int b = 0; b < 8; b++) {
                    if(diff & (1 << b)) {
                        if(got & (1 << b)) st.bitTo1[b]++;
                        else               st.bitTo0[b]++;
                    }
                }
            }
        }

        if(bad) {
            st.dataBad++; res = 'c';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: %lu bad bytes, 1st at %lu: got %02X expected %02X (bits %02X), parity errors %lu\r\n",
                              (unsigned long) opNo, what, (unsigned long) byteCount, xorVal, (unsigned long) bad,
                              (unsigned long) firstBad, firstGot, firstExp, (uint8_t) (firstGot ^ firstExp), (unsigned long) x.parityErrors);
            }
        } else if(x.inCount < byteCount) {
            st.shortXfer++; res = 'l';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: only %lu bytes came\r\n", (unsigned long) opNo, what,
                              (unsigned long) byteCount, xorVal, (unsigned long) x.inCount);
            }
        } else if(x.status != 0) {
            st.statusBad++; res = 's';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: data OK but status %02X\r\n", (unsigned long) opNo, what,
                              (unsigned long) byteCount, xorVal, x.status);
            }
        } else if(x.parityErrors) {
            st.parityOnly++; res = 'p';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: data OK but %lu parity errors (a TT with parity on would fail this)\r\n",
                              (unsigned long) opNo, what, (unsigned long) byteCount, xorVal, (unsigned long) x.parityErrors);
            }
        }
    } else {
        if(x.status == STATUS_E_CRC) {
            st.dataBad++; res = 'c';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: the host got bad data (E_CRC) - details in the host's core_hdd.log\r\n",
                              (unsigned long) opNo, what, (unsigned long) byteCount, xorVal);
            }
        } else if(x.status != 0) {
            st.statusBad++; res = 's';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: status %02X\r\n", (unsigned long) opNo, what,
                              (unsigned long) byteCount, xorVal, x.status);
            }
        } else if(x.outCount < byteCount) {
            st.shortXfer++; res = 'l';
            if(verbose) {
                Serial.printf("\r\n  #%lu %s %lu B xor %04X: the target took only %lu bytes\r\n", (unsigned long) opNo, what,
                              (unsigned long) byteCount, xorVal, (unsigned long) x.outCount);
            }
        }
    }

    if(res == '*') {
        st.ok++;
        st.bytes += byteCount;
    }
    return res;
}

static void printStats(uint32_t elapsedMs)
{
    Serial.printf("\r\n--- %lu ops: %lu OK | sel fail %lu, timeout %lu, bus free %lu, bad data %lu, bad status %lu, short %lu, parity only %lu",
                  (unsigned long) st.ops, (unsigned long) st.ok, (unsigned long) st.selFail, (unsigned long) st.timeout,
                  (unsigned long) st.busFree, (unsigned long) st.dataBad, (unsigned long) st.statusBad,
                  (unsigned long) st.shortXfer, (unsigned long) st.parityOnly);
    if(st.stuck) Serial.printf(", bus stuck %lu", (unsigned long) st.stuck);
    Serial.printf("\r\n    parity errors on DATA IN: %lu", (unsigned long) st.parityErrors);
    if(elapsedMs) {
        Serial.printf(", %lu kB OK in %lu s (%lu kB/s)", (unsigned long) (st.bytes / 1024), (unsigned long) (elapsedMs / 1000),
                      (unsigned long) ((st.bytes * 1000 / 1024) / elapsedMs));
    }
    Serial.printf("\r\n");

    bool anyBit = false;
    for(int b = 0; b < 8; b++) if(st.bitTo1[b] || st.bitTo0[b]) anyBit = true;
    if(anyBit) {
        Serial.printf("    read bit errors per data line (read as 1 / read as 0):\r\n   ");
        for(int b = 0; b < 8; b++) {
            Serial.printf(" DB%d %lu/%lu", b, (unsigned long) st.bitTo1[b], (unsigned long) st.bitTo0[b]);
        }
        Serial.printf("\r\n");
    }
}

//---------------------------------------------------------------------------------------------------------------------
// menu actions

static bool keyPressed(void)
{
    if(Serial.available()) {
        while(Serial.available()) Serial.read();
        return true;
    }
    return false;
}

static void scanBus(void)
{
    Serial.printf("\r\nScanning (INQUIRY on IDs 0..6):\r\n");
    static const uint8_t inquiry[6] = {0x12, 0, 0, 0, 36, 0};

    for(uint8_t id = 0; id < 7; id++) {
        uint8_t data[36];
        memset(data, ' ', sizeof(data));

        Xfer x;
        x.id = id; x.cdb = inquiry; x.cdbLen = 6; x.inBuf = data; x.inMax = sizeof(data); x.outBuf = NULL; x.outLen = 0;
        x.timeoutUs = 3000000;

        bool good = scsiRun(x);
        Serial.printf("  ID %d: ", id);

        if(!good && x.err == E_SEL_TIMEOUT) {
            Serial.printf("-\r\n");
            continue;
        }
        if(!good) {
            Serial.printf("selected, but the command failed\r\n");
            printXferError(x);
            continue;
        }

        char vendor[9], product[17], rev[5];
        memcpy(vendor, data + 8, 8);    vendor[8]   = 0;
        memcpy(product, data + 16, 16); product[16] = 0;
        memcpy(rev, data + 32, 4);      rev[4]      = 0;
        for(char* p = vendor;  *p; p++) if(*p < 32 || *p > 126) *p = '.';
        for(char* p = product; *p; p++) if(*p < 32 || *p > 126) *p = '.';
        for(char* p = rev;     *p; p++) if(*p < 32 || *p > 126) *p = '.';

        Serial.printf("'%s' '%s' '%s', type %02X, %lu bytes, status %02X", vendor, product, rev, data[0] & 0x1f,
                      (unsigned long) x.inCount, x.status);
        if(x.parityErrors) Serial.printf(", %lu PARITY ERRORS", (unsigned long) x.parityErrors);
        Serial.printf("\r\n");
    }
}

static void speedTest(void)
{
    Serial.printf("\r\nSpeed test on ID %d: 20 x %d bytes TEST_READ, then TEST_WRITE\r\n", targetId, MAX_BYTES);

    for(int pass = 0; pass < 2; pass++) {
        bool readNotWrite = (pass == 0);
        statsClear();
        uint32_t start = millis();
        uint32_t failed = 0;

        for(int i = 0; i < 20; i++) {
            char c = ceTestOp(readNotWrite, MAX_BYTES, 0xC0DE + i, i + 1);
            if(c != '*') failed++;
        }

        uint32_t ms = millis() - start;
        if(ms == 0) ms = 1;
        Serial.printf("  %s: %lu kB/s (%lu of 20 failed)\r\n", readNotWrite ? "read " : "write",
                      (unsigned long) ((st.bytes * 1000 / 1024) / ms), (unsigned long) failed);
    }
    Serial.printf("  (bit-banged by this tester - its own limit is roughly 1.5 - 3 MB/s, the TT does ~1.5 MB/s)\r\n");
}

// alternating TEST_WRITE / TEST_READ with random sizes (multiples of 512 B) and xor values
static void reliabilityTest(uint32_t opCount)
{
    if(opCount) Serial.printf("\r\nReliability test on ID %d: %lu ops, any key stops\r\n", targetId, (unsigned long) opCount);
    else        Serial.printf("\r\nReliability test on ID %d: until a key is pressed\r\n", targetId);
    Serial.printf("  * OK, c bad data, p parity error only, s bad status, l short transfer, _ timeout, f bus free, S selection\r\n");

    statsClear();
    uint32_t start = millis();
    uint32_t col = 0;
    uint32_t lastStats = start;

    for(uint32_t op = 1; opCount == 0 || op <= opCount; op++) {
        if(keyPressed()) break;

        bool readNotWrite = (op & 1) == 0;
        uint32_t sectors = (op % 8 == 0) ? 254 : 1 + (rand() % 254);       // every 8th the biggest one
        uint16_t xorVal = (uint16_t) rand();

        if(col == 0) Serial.printf("  ");
        char c = ceTestOp(readNotWrite, sectors * 512, xorVal, op);
        Serial.printf("%c", c);

        if(++col >= 64) {
            col = 0;
            Serial.printf("  %lu/%lu\r\n", (unsigned long) st.ok, (unsigned long) st.ops);
        }

        if(millis() - lastStats > 60000) {          // stats every minute on the long test
            lastStats = millis();
            printStats(lastStats - start);
            col = 0;
        }
    }

    printStats(millis() - start);
}

static void showBus(void)
{
    uint32_t v = sio_hw->gpio_in;
    Serial.printf("\r\nBus now (1 = asserted): BSY %d REQ %d I/O %d C/D %d MSG %d | data %02X parity %d | "
                  "SEL out %d (L also on RST), ACK out %d, DATA_DIR %d | raw %08lX\r\n",
                  asserted(v, BSY_MASK), asserted(v, REQ_MASK), asserted(v, IO_MASK), asserted(v, CD_MASK),
                  asserted(v, MSG_MASK), (uint8_t) ~v, asserted(v, DBP_MASK), asserted(v, SEL_MASK),
                  asserted(v, ACK_MASK), (v & DIR_MASK) ? 1 : 0, (unsigned long) v);
}

static void showMenu(void)
{
    Serial.printf("\r\n=== CE SCSI tester " TESTER_VERSION " (" TESTER_TYPE ", %lu MHz) - target ID %d, verbose %s ===\r\n",
                  (unsigned long) (clock_get_hz(clk_sys) / 1000000), targetId, verbose ? "on" : "off");
    Serial.printf("  s     scan the bus (INQUIRY on IDs 0..6)\r\n");
    Serial.printf("  0..6  set the target ID\r\n");
    Serial.printf("  p     speed test (20 x 127 kB read, then write)\r\n");
    Serial.printf("  r     reliability test, 500 ops (write / read, random sizes)\r\n");
    Serial.printf("  l     long reliability test, until a key is pressed\r\n");
    Serial.printf("  v     verbose on / off (details of each failure)\r\n");
    Serial.printf("  b     show the bus lines\r\n");
    Serial.printf("  ?     this menu\r\n");
}

//---------------------------------------------------------------------------------------------------------------------

void setup()
{
    Serial.begin(115200);

    // parity table: odd parity on the bus, GPIO L = asserted
    for(int d = 0; d < 256; d++) {
        uint32_t parityAsserted = (__builtin_popcount(d) & 1) ? 0 : 1;
        outTable[d] = ((uint32_t) (~d & 0xFF)) | (parityAsserted ? 0 : DBP_MASK);
    }
    deskewCycles = clock_get_hz(clk_sys) / 10000000 + 1;       // ~100 ns

    // outputs inactive (H) before they are enabled
    const uint outs[] = {PIN_DATA_DIR, PIN_SEL_OUT, PIN_ACK_OUT, PIN_BSY_OUT};
    for(uint p : outs) {
        gpio_init(p);
        gpio_put(p, p == PIN_DATA_DIR ? 0 : 1);
        gpio_set_dir(p, GPIO_OUT);
    }

    for(uint p = PIN_DB0; p <= PIN_DBP; p++) {          // data: inputs with pull-ups, value H (deasserted) for later
        gpio_init(p);
        gpio_put(p, 1);
        gpio_set_pulls(p, true, false);
        gpio_set_slew_rate(p, GPIO_SLEW_RATE_FAST);
    }

    const uint ins[] = {PIN_CD_IN, PIN_REQ_IN, PIN_BSY_IN, PIN_IO_IN, PIN_MSG_IN};
    for(uint p : ins) {
        gpio_init(p);
        gpio_set_pulls(p, true, false);
    }

    setDataIn();
}

void loop()
{
    static bool menuShown = false;

    if(!Serial) {               // wait for the terminal
        menuShown = false;
        delay(50);
        return;
    }

    if(!menuShown) {
        menuShown = true;
        delay(200);
        Serial.printf("\r\n%s\r\n", fwId);
        showMenu();
        Serial.printf("> ");
    }

    if(!Serial.available()) return;

    char c = Serial.read();
    switch(c) {
        case 's': case 'S': scanBus(); break;
        case 'p': case 'P': speedTest(); break;
        case 'r': case 'R': reliabilityTest(500); break;
        case 'l': case 'L': reliabilityTest(0); break;
        case 'v': case 'V': verbose = !verbose; Serial.printf("\r\nverbose %s\r\n", verbose ? "on" : "off"); break;
        case 'b': case 'B': showBus(); break;
        case '?': case 'h': case 'H': showMenu(); break;
        case '\r': case '\n': break;
        default:
            if(c >= '0' && c <= '6') {
                targetId = c - '0';
                Serial.printf("\r\ntarget ID %d\r\n", targetId);
            } else {
                showMenu();
            }
            break;
    }
    if(c != '\n') Serial.printf("> ");
}
