#include "pico/stdlib.h"
#include "pico/time.h"
#include "pico/multicore.h"
#include "pico/sync.h"
#include "pico/unique_id.h"

#include <EEPROM.h>

#include "utils.h"
#include "defs.h"
#include "neopixel.h"

volatile bool hasTimedOut = false;
volatile uint8_t timerRunning = false;
alarm_id_t timer_id = 0;    // Will hold the alarm handle
volatile uint32_t timerGeneration = 0;  // changed on each timeout start / clear, so a late callback of an old alarm can be recognized

mutex_t debugMutex;

struct TSettings settings;

// true: the debug output goes to KEYB_TX at 115200 baud, IKBD functionality is off (debug dongle detected / DEBUG_TO_IKBD)
bool debugToIkbd = false;

// true: no IKBD functionality - debugToIkbd, or the W6300 uses the IKBD pins (see wiznetDetect())
bool ikbdOff = false;

uint8_t wizChip = WIZ_W6100;
uint8_t wizDetected = WIZ_NONE;
uint32_t wizDetectUs = 0;

#ifdef LOG_LED
#include "uart_tx.pio.h"

PIO pioUartDebugTx;
uint smUartDebugTx;

queue_t fifoDebug;
#endif

uint16_t getWord(uint8_t *bfr)
{
    uint16_t val = 0;

    val = bfr[0];       // get hi
    val = val << 8;

    val |= bfr[1];      // get lo

    return val;
}

uint32_t getDword(uint8_t *bfr)
{
    uint32_t val = 0;

    val = bfr[0];       // get hi
    val = val << 8;

    val |= bfr[1];      // get mid hi
    val = val << 8;

    val |= bfr[2];      // get mid lo
    val = val << 8;

    val |= bfr[3];      // get lo

    return val;
}

uint32_t get24bits(uint8_t *bfr)
{
    uint32_t val = 0;

    val  = bfr[0];       // get hi
    val  = val << 8;

    val |= bfr[1];      // get mid
    val  = val << 8;

    val |= bfr[2];      // get lo

    return val;
}

void storeWord(uint8_t *bfr, uint16_t val)
{
    bfr[0] = val >> 8;  // store hi
    bfr[1] = val;       // store lo
}

void storeDword(uint8_t *bfr, uint32_t val)
{
    bfr[0] = val >> 24; // store hi
    bfr[1] = val >> 16; // store mid hi
    bfr[2] = val >>  8; // store mid lo
    bfr[3] = val;       // store lo
}

void store24bits(uint8_t *bfr, uint32_t val)
{
    bfr[0] = val >> 16;
    bfr[1] = val >>  8;
    bfr[2] = val;
}

int64_t timer_callback(alarm_id_t id, void *user_data) {
    if((uint32_t)(uintptr_t) user_data != timerGeneration) {    // callback of an alarm which was cancelled meanwhile (it runs on the other core), ignore
        return 0;
    }

    hasTimedOut = true;
    timerRunning = false;
    return 0;   // 0 = do NOT reschedule (one-shot)
}

void timeoutStart(uint32_t durationMs)
{
// #ifdef LOG_MORE
//     debug("timeoutStart %d at %d", durationMs, millis());
// #endif

    timeoutClear();             // if already running, cancel old one

    // set the flags before adding the alarm - if this core gets stalled (e.g. by flash lockout), the alarm might fire before add_alarm_in_ms() returns
    hasTimedOut = false;
    timerRunning = true;

    alarm_id_t id = add_alarm_in_ms(durationMs, timer_callback, (void *)(uintptr_t) timerGeneration, false);

    if(id <= 0) {               // no free alarm slot (< 0) or the time has already passed (0) - time out now instead of waiting forever
        hasTimedOut = true;
        timerRunning = false;
        return;
    }

    timer_id = id;
}

void timeoutClear(void)
{
// #ifdef LOG_MORE
//  debug("timeoutClear\n");
// #endif

    timerGeneration++;          // if the alarm callback is just running on the other core, it will be ignored

    if (timerRunning) {
        timerRunning = false;
        cancel_alarm(timer_id);
    }

    hasTimedOut = false;
    timerRunning = false;
}

void cmdTimeoutChangeLength(uint32_t newPeriod)
{
    timeoutClear();
    timeoutStart(newPeriod);
}

void longTimeout_basedOnSectorCount(uint16_t sectorCount)
{
    uint32_t mbCount       = (sectorCount >> 11) + 1;                  // convert sector count into megabytes (rounded up)
    uint32_t timeoutSecs   = mbCount       * CMD_TIMEOUT_SECS_PER_MB;  // convert MBs into seconds
    uint32_t timeoutPeriod = timeoutSecs   * CMD_TIMEOUT_ONESECOND;    // and convert seconds into ms

    uint32_t timeoutDuration = MIN(timeoutPeriod, 30000);        // Now limit the timeout period to 30 s
    cmdTimeoutChangeLength(timeoutDuration);
}

void storeHeader(uint8_t *bfr, uint16_t atnCode, uint32_t txLen)
{
    storeDword(bfr, 0xc050d1c5); //  0..3: 0xc050d1c5 [COSmODICS] (4 bytes)
    storeWord(bfr + 4, atnCode); //  4..5: ATN code (2 bytes)
    storeDword(bfr + 6, txLen);  //  6..9: txLen (4 bytes)
}

extern volatile bool core1running;

void saveSettings(void)
{
    // Pause core 1 while writing flash - but only when it runs, otherwise the lockout waits for its ack forever.
    // (Default settings get saved in setup() on the first boot of a new board, before core 1 is launched.)
    bool lockout = core1running;

    if(lockout) {
        multicore_lockout_start_blocking();
    }

    settings.magic = SETTINGS_MAGIC;

    uint8_t* pSettings = (uint8_t*) &settings;
    for(int i=0; i<sizeof(settings); i++) {
        EEPROM.write(i, pSettings[i]);
    }

    EEPROM.commit();

    if(lockout) {
        multicore_lockout_end_blocking();
    }
}

// Create MAC address from the flash unique ID - different for each board, but the same after EEPROM gets erased.
// (random() can't be used, it's not seeded and would give all the devices the same MAC.)
void makeMacFromBoardId(uint8_t *mac)
{
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);  // cached at boot, so safe to call from any core without flash access

    memset(mac, 0, 6);
    for(int i=0; i<PICO_UNIQUE_BOARD_ID_SIZE_BYTES; i++) {     // fold 8 bytes of ID into 6 bytes of MAC
        mac[i % 6] ^= id.id[i];
    }

    mac[0] = (mac[0] & 0xFC) | 0x02;    // locally administered + unicast
}

static uint8_t ledColorsCheck(void)
{
    uint8_t check = LED_COLORS_CHECK;

    for(int i=0; i<3; i++) {
        check ^= settings.ledAcsi[i] ^ settings.ledScsi[i];
    }

    return check;
}

static bool isBlack(const uint8_t* rgb)
{
    return (rgb[0] | rgb[1] | rgb[2]) == 0;
}

static void storeRgb(uint8_t* rgb, uint32_t color)
{
    rgb[0] = (uint8_t) (color >> 16);
    rgb[1] = (uint8_t) (color >> 8);
    rgb[2] = (uint8_t) color;
}

// garbage (not stored yet) or black (LED would look dead)? the defaults - in RAM only, stored when the host sends colors
static void ledColorsValidate(void)
{
    if(settings.ledCheck != ledColorsCheck() || isBlack(settings.ledAcsi) || isBlack(settings.ledScsi)) {
        storeRgb(settings.ledAcsi, LED_RUNNING_ACSI_DEFAULT);
        storeRgb(settings.ledScsi, LED_RUNNING_SCSI_DEFAULT);
        settings.ledCheck = ledColorsCheck();
    }

    ledSetRunningColors(settings.ledAcsi, settings.ledScsi);
}

// From the host on each connect, and when changed in the web UI. Stored only when different - the flash write pauses core 1.
void ledColorsReceived(const uint8_t* acsiRgb, const uint8_t* scsiRgb)
{
    if(isBlack(acsiRgb) || isBlack(scsiRgb)) {      // the host doesn't send black, so something's wrong - keep what we have
        return;
    }

    if(memcmp(settings.ledAcsi, acsiRgb, 3) == 0 && memcmp(settings.ledScsi, scsiRgb, 3) == 0) {
        return;                                     // the same - no flash write
    }

    memcpy(settings.ledAcsi, acsiRgb, 3);
    memcpy(settings.ledScsi, scsiRgb, 3);
    settings.ledCheck = ledColorsCheck();
    ledSetRunningColors(settings.ledAcsi, settings.ledScsi);

    debug("ledColorsReceived - storing ACSI: %02X%02X%02X, SCSI: %02X%02X%02X\n", acsiRgb[0], acsiRgb[1], acsiRgb[2],
          scsiRgb[0], scsiRgb[1], scsiRgb[2]);

    saveSettings();
}

void loadSettings(void)
{
    EEPROM.begin(512);

    // read settings from eeprom
    uint8_t* pSettings = (uint8_t*) &settings;
    for(int i=0; i<sizeof(settings); i++) {
        pSettings[i] = EEPROM.read(i);
    }

    // if settings are not stored yet, store default settings
    if(settings.magic != SETTINGS_MAGIC) {
        settings.magic = SETTINGS_MAGIC;
        settings.enabledIDs = 1;

        makeMacFromBoardId(settings.mac);

        settings.ledCheck = ~ledColorsCheck();      // not valid - the defaults below
        ledColorsValidate();

        saveSettings();
    }

    ledColorsValidate();
}

// ---------------------------------------------------------------------------------------------------------------------
// W6100 vs W6300 detection. Both chips read the same chip ID (CIDR0 = 0x61), but the EVB-Pico boards wire them to
// different pins, so the chip is told by which bus answers:
//
//              CSn     SCK     MOSI/IO0    MISO/IO1    IO2     IO3     RSTn    INTn
//  W6100       GP17    GP18    GP19        GP16        -       -       GP20    GP21
//  W6300       GP16    GP17    GP18        GP19        GP20    GP21    GP22    GP15
//
// Both probes read CIDR0 (common register 0x0000) bit-banged, touching only GP16..GP21 - never GP15 / GP22 (W6300 INTn /
// RSTn, KEYB_RX / KEYB_TX on the W6100). The W6100 probe goes first: on a W6300 board it holds W6300 CSn (GP16) H with
// the pull-up, so the W6300 ignores it. The W6300 probe drives GP16, which is the W6100 MISO - it runs only after the
// W6100 didn't answer for WIZ_W6100_WAIT_MS, so a healthy W6100 board never gets it.
// Nothing answered = W6100 (as before this detection), so a slow W6100 never loses its IKBD.

#define WIZ_W6100_WAIT_MS       200     // the W6100 may still be in reset / PLL lock right after power on
#define WIZ_W6300_WAIT_MS       100
#define WIZ_CHIP_ID             0x61    // CIDR0 of both W6100 and W6300

#define WIZ_PROBE_HALF_US       1       // half of SCK period of the bit-banged probe - 500 kHz

static void wizPinOut(uint pin, bool level)
{
    gpio_init(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
}

// W6100 SPI mode 0 on its pins: address 0x0000, control 0x00 (common block, read, variable length), read 1 B
static uint8_t wizProbeW6100(void)
{
    const uint miso = 16, cs = 17, sck = 18, mosi = 19;

    gpio_init(miso);
    gpio_set_dir(miso, GPIO_IN);
    gpio_pull_up(miso);                 // W6300 board: this is W6300 CSn - keep it deselected
    wizPinOut(cs, 1);
    wizPinOut(sck, 0);
    wizPinOut(mosi, 0);
    busy_wait_us_32(WIZ_PROBE_HALF_US);

    gpio_put(cs, 0);
    busy_wait_us_32(WIZ_PROBE_HALF_US);

    for(int i=0; i<24; i++) {           // 3 header bytes, all 0
        gpio_put(mosi, 0);
        busy_wait_us_32(WIZ_PROBE_HALF_US);
        gpio_put(sck, 1);
        busy_wait_us_32(WIZ_PROBE_HALF_US);
        gpio_put(sck, 0);
    }

    uint8_t val = 0;
    for(int i=0; i<8; i++) {            // data, MSB first, sampled with SCK H
        busy_wait_us_32(WIZ_PROBE_HALF_US);
        gpio_put(sck, 1);
        busy_wait_us_32(WIZ_PROBE_HALF_US);
        val = (val << 1) | (gpio_get(miso) ? 1 : 0);
        gpio_put(sck, 0);
    }

    busy_wait_us_32(WIZ_PROBE_HALF_US);
    gpio_put(cs, 1);
    busy_wait_us_32(WIZ_PROBE_HALF_US);
    return val;
}

// W6300 quad mode on its pins, the frame as the arduino-pico W6300 driver sends it (lwIP_w6300 wiznet_pio_qspi.c):
// opcode 0x80 (quad, read, common block) 1 bit per SCK on IO0, address 0x0000 in 4 nibbles, 1 dummy byte (2 nibbles),
// IO0..3 turned to inputs, then 2 nibbles of data (high first). Nibble bit 0 = IO0.
static void wizQuadOut(uint8_t nibble)
{
    const uint sck = 17, io0 = 18;

    for(int b=0; b<4; b++) {
        gpio_put(io0 + b, (nibble >> b) & 1);
    }
    busy_wait_us_32(WIZ_PROBE_HALF_US);
    gpio_put(sck, 1);
    busy_wait_us_32(WIZ_PROBE_HALF_US);
    gpio_put(sck, 0);
}

static uint8_t wizQuadIn(void)
{
    const uint sck = 17, io0 = 18;

    busy_wait_us_32(WIZ_PROBE_HALF_US);
    gpio_put(sck, 1);
    busy_wait_us_32(WIZ_PROBE_HALF_US);
    uint8_t nibble = (gpio_get_all() >> io0) & 0x0f;
    gpio_put(sck, 0);
    return nibble;
}

static uint8_t wizProbeW6300(void)
{
    const uint cs = 16, sck = 17, io0 = 18;
    const uint8_t opcode = 0x80;

    wizPinOut(cs, 1);
    wizPinOut(sck, 0);
    for(int b=0; b<4; b++) {
        wizPinOut(io0 + b, 0);
    }
    busy_wait_us_32(WIZ_PROBE_HALF_US);

    gpio_put(cs, 0);

    for(int i=7; i>=0; i--) {           // opcode on IO0
        wizQuadOut((opcode >> i) & 1);
    }
    for(int i=0; i<6; i++) {            // address 0x0000 (4 nibbles) + dummy byte (2 nibbles)
        wizQuadOut(0);
    }

    for(int b=0; b<4; b++) {            // turn around - the W6300 drives IO0..3 now
        gpio_put(io0 + b, 0);
        gpio_set_dir(io0 + b, GPIO_IN);
    }

    uint8_t val = wizQuadIn() << 4;
    val |= wizQuadIn();

    busy_wait_us_32(WIZ_PROBE_HALF_US);
    gpio_put(cs, 1);
    busy_wait_us_32(WIZ_PROBE_HALF_US);
    return val;
}

static void wizPinsRelease(void)
{
    for(uint pin = 16; pin <= 21; pin++) {
        gpio_init(pin);                 // SIO input
    }
}

uint8_t wiznetDetect(void)
{
    uint32_t start = time_us_32();
    wizDetected = WIZ_NONE;

    while(time_us_32() - start < WIZ_W6100_WAIT_MS * 1000) {
        if(wizProbeW6100() == WIZ_CHIP_ID) {
            wizDetected = WIZ_W6100;
            break;
        }
        busy_wait_us_32(500);
    }

    if(wizDetected == WIZ_NONE) {
        uint32_t start2 = time_us_32();

        while(time_us_32() - start2 < WIZ_W6300_WAIT_MS * 1000) {
            if(wizProbeW6300() == WIZ_CHIP_ID) {
                wizDetected = WIZ_W6300;
                break;
            }
            busy_wait_us_32(500);
        }
    }

    wizPinsRelease();
    gpio_set_pulls(16, false, true);    // undo the probe's pull-up - back to the reset default (pull-down)

    if(wizDetected == WIZ_W6300) {
        wizPinOut(16, 1);               // W6300 CSn H till Ethernet.initW6300() takes the pins
    } else {
        wizPinOut(17, 1);               // W6100 CSn H till Ethernet.init() takes the pins
    }

    wizChip = (wizDetected == WIZ_W6300) ? WIZ_W6300 : WIZ_W6100;
    wizDetectUs = time_us_32() - start;
    return wizChip;
}

// ---------------------------------------------------------------------------------------------------------------------
// Debug dongle detection - J1 pin 2 (KEYB_TX, to the Atari) shorted to J1 pin 3 (KEYB_RX, from the Atari).
// Call it first in setup(), before anything that can hang. Takes ~5 ms, touches only GP22 and GP15.
// Sends 3 bytes at the IKBD baud rate on KEYB_TX (bit-banged) and checks that every bit (incl. start / stop and the idle
// before them) comes back on KEYB_RX. The bytes are key break codes (ESC, SPACE, RETURN) - if a powered Atari is
// connected instead of the dongle, TOS ignores the release of a key that wasn't pressed.
// No false detection: a powered Atari drives KEYB_RX itself (idle H), an unpowered one holds it L, nothing connected = H (R2).
bool debugDongleDetect(void)
{
#if DEBUG_TO_IKBD
    debugToIkbd = true;                 // forced at compile time
    return true;
#elif !defined(LOG_LED)
    return false;                       // no debug output to redirect, keep IKBD working
#else
    static const uint8_t pattern[3] = {0x81, 0xB9, 0x9C};  // break codes: ESC, SPACE, RETURN
    const uint32_t bitUs = 128;         // 1 / IKBD_BAUD_RATE (7812) = 128 us

    gpio_init(PIN_KEYB_RX);
    gpio_set_dir(PIN_KEYB_RX, GPIO_IN);
    gpio_pull_up(PIN_KEYB_RX);

    gpio_init(PIN_KEYB_TX);
    gpio_put(PIN_KEYB_TX, 1);           // idle H
    gpio_set_dir(PIN_KEYB_TX, GPIO_OUT);

    // the bit stream: 10 bits idle (lets the receiver see an idle line), then each byte as 8N1, LSB first
    uint8_t bits[10 + 3 * 10];
    int cnt = 0;

    for(int i=0; i<10; i++) {
        bits[cnt++] = 1;
    }

    for(int b=0; b<3; b++) {
        bits[cnt++] = 0;                                // start bit
        for(int i=0; i<8; i++) {
            bits[cnt++] = (pattern[b] >> i) & 1;        // data bits
        }
        bits[cnt++] = 1;                                // stop bit
    }

    bool match = true;
    uint32_t start = time_us_32();

    for(int i=0; i<cnt; i++) {
        uint32_t bitStart = start + i * bitUs;      // absolute deadlines - no drift of the baud rate

        gpio_put(PIN_KEYB_TX, bits[i]);

        while((int32_t) (time_us_32() - (bitStart + bitUs / 2)) < 0);  // sample in the middle of the bit
        if(gpio_get(PIN_KEYB_RX) != bits[i]) {
            match = false;
        }

        while((int32_t) (time_us_32() - (bitStart + bitUs)) < 0);       // till the end of the bit

        // On mismatch stop early, but only on the idle line or after a stop bit - the Atari never gets a broken frame.
        bool idleOrStop = (i < 10) || ((i - 10) % 10) == 9;
        if(!match && idleOrStop) {
            break;
        }
    }

    gpio_put(PIN_KEYB_TX, 1);           // leave KEYB_TX idle H till ikbdInit() / debugInit() take it over

    debugToIkbd = match;
    return match;
#endif
}

void debugInit(void)
{
    mutex_init(&debugMutex);

#ifdef LOG_UART
    // uart0 for debug strings
    Serial1.begin(115200);
#endif

#ifdef LOG_LED
    uint offset;

    uint pin = debugToIkbd ? PIN_KEYB_TX : PIN_DEBUG_TX_LED;

    bool success = pio_claim_free_sm_and_add_program_for_gpio_range(&uart_tx_program, &pioUartDebugTx, &smUartDebugTx, &offset, pin, 1, true);
    if(!success) { debug("Failed to claim PIO SM for UART\n"); while(1); }

    uart_tx_program_init(pioUartDebugTx, smUartDebugTx, offset, pin, 115200);

    queue_init(&fifoDebug, 1, 1024);
#endif
}

#ifdef LOG_LED
void debugFromQueue(void)
{
    while(!queue_is_empty(&fifoDebug)) {
        char c;
        queue_try_remove(&fifoDebug, &c);
        uart_tx_program_putc(pioUartDebugTx, smUartDebugTx, c);
    }
}
#endif

void debug(const char *fmt, ...)
{
    // Not from IRQ handlers - if the interrupted code on this core holds debugMutex, we would wait for it forever.
    if(__get_current_exception() != 0) {
        return;
    }

    mutex_enter_blocking(&debugMutex);

    // static - too big for the core stacks (core 1 has just 2 kB), and debugMutex makes sure only one caller uses them
    static char buf[1024];
    static char buf2[2 * sizeof(buf)];      // each char might get extra \r

    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    if(len < 0) {                           // encoding error, nothing to show
        mutex_exit(&debugMutex);
        return;
    }

    if(len >= (int) sizeof(buf)) {          // output was truncated, vsnprintf returns the length it wanted to write
        len = sizeof(buf) - 1;
    }

    // replace \n with \n\r
    int j=0;
    for(int i=0; i<len; i++) {
        buf2[j++] = buf[i];

        if(buf[i] == '\n') {
            buf2[j++] = '\r';
        }
    }
    buf2[j] = 0;

#ifdef LOG_UART
    // use uart0 for debug strings
    uart_puts(uart0, buf2);
#endif

#ifdef LOG_LED
    if(get_core_num() == 1)         // core 1 - just add to fifo
    {
        int i = 0;

        while(buf2[i] != 0) {
            queue_try_add(&fifoDebug, &buf2[i]);
            i++;
        }
    }
    else                            // core 0 - actually send to uart
    {
        uart_tx_program_puts(pioUartDebugTx, smUartDebugTx, buf2);
    }
#endif

    mutex_exit(&debugMutex);
}

static const char *gpio_func_name(uint func) {
    switch (func) {
#if defined(PICO_RP2350)
        case GPIO_FUNC_PIO2:  return "PIO2";
#else
        case GPIO_FUNC_XIP:   return "XIP";
#endif
        case GPIO_FUNC_SPI:   return "SPI";
        case GPIO_FUNC_UART:  return "UART";
        case GPIO_FUNC_I2C:   return "I2C";
        case GPIO_FUNC_PWM:   return "PWM";
        case GPIO_FUNC_SIO:   return "SIO";
        case GPIO_FUNC_PIO0:  return "PIO0";
        case GPIO_FUNC_PIO1:  return "PIO1";
        case GPIO_FUNC_GPCK:  return "GPCK";
        default:              return "UNKNOWN";
    }
}

void dump_gpio(uint gpio)
{
    if (gpio >= 31) {
        debug("GPIO %u is invalid\n", gpio);
        return;
    }

    // CTRL register (function select, overrides)
    uint32_t ctrl = io_bank0_hw->io[gpio].ctrl;

    uint func = (ctrl >> IO_BANK0_GPIO0_CTRL_FUNCSEL_LSB) &
                IO_BANK0_GPIO0_CTRL_FUNCSEL_BITS;

    // PAD register (pullups, drive strength, etc.)
    uint32_t pad = pads_bank0_hw->io[gpio];

    // SIO state
    bool sio_out_en = sio_hw->gpio_oe & (1u << gpio);
    bool sio_out    = sio_hw->gpio_out & (1u << gpio);
    bool sio_in     = sio_hw->gpio_in & (1u << gpio);

    debug("GPIO %u\n", gpio);
    debug("  Function       : %s (%u)\n", gpio_func_name(func), func);

    if (func == GPIO_FUNC_SIO) {
        debug("  SIO direction  : %s\n", sio_out_en ? "OUTPUT" : "INPUT");
        debug("  SIO output val : %u\n", sio_out ? 1 : 0);
        debug("  SIO input val  : %u\n", sio_in ? 1 : 0);
    } else {
        debug("  SIO            : not active (controlled by peripheral)\n");
        debug("  Input level    : %u\n", sio_in ? 1 : 0);
    }
}
