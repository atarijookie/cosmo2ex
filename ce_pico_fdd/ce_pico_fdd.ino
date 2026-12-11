/*
    ce_pico_fdd - CosmosEx FDD on the Raspberry Pi Pico 2 W

    Arduino IDE settings needed to compile it (the same as FQBN_FDD in firmware/compile.sh and in readme.md - keep
    them in sync; the release file is ce_pico_fdd_PICO-2W.uf2):

    - core: Raspberry Pi Pico/RP2040/RP2350 by Earle F. Philhower (arduino-pico), version 5.4.2
            (Boards Manager URL: https://github.com/earlephilhower/arduino-pico/releases/download/global/package_rp2040_index.json)
    - no extra libraries - all used ones come with the core

    Tools menu:
    - Board:                Raspberry Pi Pico 2W
    - CPU Architecture:     ARM
    - Flash Size:           4MB (Sketch: 2MB, FS: 2MB)  - the FS is needed for the firmware update from the web UI (new +
                                                          previous firmware); another FS size = different flash layout,
                                                          the web update refuses it and the device must be flashed via USB
    - CPU Speed:            150 MHz
    - Optimize:             Small (-Os) (standard)
    - Operating System:     None
    - Profiling:            Disabled
    - RTTI:                 Disabled
    - Stack Protector:      Disabled
    - C++ Exceptions:       Disabled
    - Debug Port:           Disabled
    - Debug Level:          None
    - USB Stack:            Pico SDK  - NOT "No USB": with it the WiFi connection to the host stalls (see readme.md)
    - IP/Bluetooth Stack:   IPv4 Only
    - WiFi Region:          Worldwide
    - Upload Method:        Picoprobe/Debugprobe (CMSIS-DAP)  - or hold BOOTSEL and copy the .uf2 onto the RP2350 drive

    After changing a .pio file run firmware/pioasm.sh ce_pico_fdd - the Arduino IDE doesn't regenerate the *.pio.h.
*/

#include <WiFi.h>

#include "pico/stdlib.h"
#include "pico/util/queue.h"
#include "hardware/uart.h"

#include "connection.h"
#include "display.h"
#include "ikbd.h"
#include "buttons.h"
#include "core1_main.h"
#include "mfm_write.h"
#include "psram.h"
#include "fw_update.h"
#include "defs.h"
#include "utils.h"
#include "settings.h"
#include "ipc.h"
#include "written_sectors.h"
#include "host_receive.h"
#include "image_browser.h"
#include "panel.h"
#include "captive_portal.h"
#include "beeper.h"
#include "neopixel.h"
#include "diag.h"
#include "debug_dongle.h"
#include "mfm_perf.h"
#include "builtin_image.h"

// Core 1 (setup1() + loop1()) does the floppy streaming and write capture, core 0 (setup() + loop()) the rest.
// The WiFi chip and lwIP are started by the arduino core before setup(), they run in the background (IRQ) on core 0.

bool core1_separate_stack = true;   // core 1 gets its own 8 kB stack instead of the 4 kB scratch one - IRQs nest deep there

extern volatile bool core1running;
volatile bool core0ready = false;   // pins set up, IPC ready - core 1 may start using them

uint16_t version[2] = {0xf026, 0x1114}; // this means: Franz, 2026-11-14
uint8_t atnSendFwVersion[ATN_SENDFWVERSION_LEN_TX];
uint8_t atnSendTrackRequest[ATN_SENDTRACK_REQ_LEN_TX];
uint8_t atnSendWholeImageRequest[TX_HEADER_SIZE];

void setupAtnBuffers(void);
void requestTrack(uint8_t side, uint8_t track);
void requestWholeImage(void);

TDrivePosition posStreamed, hwPosition;

uint8_t trackData0[READTRACKDATA_SIZE_BYTES];
uint8_t trackData1[READTRACKDATA_SIZE_BYTES];

extern bool connectedToHost;

uint8_t mac[6];

int imageState = IMAGE_NOT_LOADED;
uint8_t imgTracks = 80, imgSides = 2, imgSectorsPerTrack = 9;
bool imgReadOnly = false;       // image can't be written (STX) - the ST sees write protected disk after the disk change

// what the ST sees on the WP line when no disk change is going on - the built-in floppy is write protected too
static bool writeProtected(void)
{
    return imgReadOnly || builtinImageActive();
}
char imageFileName[32];
bool diskChanged = false;
bool diskChangeActive = false;  // pins inverted for the disk change now
uint32_t diskChangeStart;


void waitForCore1Running(void)
{
    int loops = 0;

    while(true) {
        sleep_ms(10);
        neopixelProcess();      // also the PSRAM error, if core 1 halted on it
        loops++;

        if(loops >= 100) {
            loops = 0;
            debug("CORE 0 waiting for CORE 1\n");
        }

        if(core1running) {
            break;
        }
    }
}

void setup(void)
{
    debugDongleDetect();    // first - before anything that can hang; ~5 ms; SV1 pin 2-3 loopback = debug output to KEYB_TX, IKBD off

    if(debugToIkbd) {
        // uart1 on KEYB_TX for debug strings - ikbdInit() leaves it alone then
        uart_init(uart1, 115200);
        gpio_set_function(PIN_KEYB_TX, UART_FUNCSEL_NUM(uart1, PIN_KEYB_TX));
    } else {
        // uart0 for debug strings (debug() writes to it directly) - TX only, its RX pin is the captive portal button
        uart_init(uart0, 115200);
        gpio_set_function(PIN_TXD_DEBUG, UART_FUNCSEL_NUM(uart0, PIN_TXD_DEBUG));
    }

    debug("\n\nsetup() starting\n");
    debug("debug output: %s\n", debugToIkbd ? "KEYB_TX, SV1 pin 2 (debug dongle / DEBUG_TO_IKBD)" : "GP0");
    debug("firmware: %s\n", fwIdent + FW_IDENT_PREFIX_LEN);
    diagPrintBootInfo();

    #define INPUTS_COUNT 6
    int inputs[INPUTS_COUNT] = {PIN_DRIVE_SEL, PIN_MOT_EN, PIN_DIR, PIN_STEP, PIN_WGATE, PIN_SIDE1};

    for (int i = 0; i < INPUTS_COUNT; i++)
    {
        gpio_set_function(inputs[i], GPIO_FUNC_SIO);
        gpio_set_dir(inputs[i], GPIO_IN);
    }

    #define OUTPUTS_COUNT 7
    int outputs[OUTPUTS_COUNT] = {PIN_DENSITY, PIN_INDEX, PIN_TRACK00, PIN_WPROTECT, PIN_DSKCHG, PIN_FLCC_OE, PIN_CS};
    int levels[OUTPUTS_COUNT]  = {          0,         1,           0,            0,          0,           1,      1};   // WP on: the built-in floppy is there first

    for (int i = 0; i < OUTPUTS_COUNT; i++)
    {
        gpio_set_function(outputs[i], GPIO_FUNC_SIO);
        gpio_set_dir(outputs[i], GPIO_OUT);
        gpio_put(outputs[i], levels[i]);
    }

    beeperInit();
    buttonsInit();
    neopixelInit();             // after buttonsInit() - the same pin
    ledSetInitStep(LED_STEP_SETUP);
    neopixelProcess();
    displayInit();

    loadSettingsFromEeprom();

    fwInfoInit();       // identity, size + MD5 of this firmware for the update in the web UI; counts the boots of a new firmware

    setupAtnBuffers();

    // keyboard: uart1 on KEYB_TX / KEYB_TX_ORIG, PIO receiver on KEYB_RX - passes the keyboard data to the ST from now on
    ikbdInit();

    ipcInit();

    // core 1 was started by the arduino core before setup(), it waits for this
    core0ready = true;
    waitForCore1Running();
    ledSetInitStep(LED_STEP_CORE1);

    // the built-in floppy, before the main loop - it blocks for seconds joining the WiFi, the ST boots meanwhile
    builtinImageStart();

    WiFi.mode(WIFI_STA);
}

// core 1 - floppy streaming, write capture
void setup1(void)
{
    while(!core0ready) {        // pins and IPC buffers are set up by core 0
        tight_loop_contents();
    }

    debug("core 1 starting\n");
    core1Setup();
}

void loop1(void)
{
    core1Loop();
}

void requestTrack(uint8_t side, uint8_t track)
{
    atnSendTrackRequest[TX_HEADER_SIZE + 0] = side;
    atnSendTrackRequest[TX_HEADER_SIZE + 1] = track;
    sendHeaderAndDataToHost(atnSendTrackRequest, ATN_SENDTRACK_REQ_LEN_TX - TX_HEADER_SIZE);
}

void requestWholeImage(void)
{
    debug("requestWholeImage\n");
    sendHeaderAndDataToHost(atnSendWholeImageRequest, 0);
}

uint32_t lastSendFwTime;

void sendFwReport(uint32_t now)
{
    lastSendFwTime = now;
    atnSendFwVersion[TX_HEADER_SIZE + 12] = deviceSettingsFlags();     // the current settings - may be changed in the captive portal
    sendHeaderAndDataToHost(atnSendFwVersion, ATN_SENDFWVERSION_LEN_TX - TX_HEADER_SIZE);
    fwInfoSendIfNeeded();   // once per connection - after the FW version, which tells the host our MAC
}

void loop(void)
{
    uint32_t now = millis();
    lastSendFwTime = now;
    uint32_t lastStatusTime = now;

    while(1)
    {
        now = millis();

        // no WiFi settings stored? WiFi setup until there are some
        captivePortalAutoStart();

        // connect to wifi, discover CE server, connect to CE server - or, in WiFi setup, serve the setup page
        if(captivePortalActive()) {
            captivePortalLoop();
        } else {
            connectToHost();
        }

        // handle any data incoming
        handleIncommingData();

        // browsing the images on the front panel - page requests, timeout, display
        browserLoop();

        // built-in floppy until the real image is loaded: its tracks, the status on it, the switch to the real image
        builtinImageLoop();

        // floppy status to the debug log, once a second while the ST uses the drive
        if (FDD_STATUS_LOG && (now - lastStatusTime) >= 1000)
        {
            lastStatusTime = now;
            core1StatusReport(imageState);
        }

        static uint32_t lastMfmPerfTime = 0;

        if (MFM_PERF_TEST && (now - lastMfmPerfTime) >= 5000)
        {
            lastMfmPerfTime = now;
            mfmPerfReport();
        }

        // send heartbeat (fw version) once a second
        if (connectedToHost && (now - lastSendFwTime) >= 1000)
        {
            sendFwReport(now);
        }

        // send sectors written by ST to host - also the ones kept while not connected
        writtenSectorsHandle();

        // request whole image if no image loaded - but only after all written sectors were sent,
        // so the image we get has them (e.g. after reconnect)
        if(connectedToHost && imageState == IMAGE_NOT_LOADED && !writtenSectorsPending())
        {
            // before requesting the whole image, send fw report, so the host will get mac address,
            // which he will use to identify this device
            sendFwReport(now);

            // now do the image request
            imageState = IMAGE_REQUESTED;
            requestWholeImage();
        }

        // when disk change happened
        if(diskChanged) {
            diskChanged = false;        // no change anymore

            if(!diskChangeActive) {     // pins not inverted yet? invert them - if they are, inverting again would undo it
                diskChangeActive = true;

                BIT_INVERT(PIN_DENSITY);    // invert pins
                gpio_put(PIN_WPROTECT, writeProtected() ? 1 : 0);   // the opposite of what it will be: the ST looks for the change
                BIT_INVERT(PIN_DSKCHG);
                // debug("DSK CHG start");
            }

            diskChangeStart = now;      // invert back 1 s after the last disk change
        }

        // after enough time passed since the disk change, need to invert pins back
        if(diskChangeActive && (now - diskChangeStart) >= 1000) {
            diskChangeActive = false;   // don't do this until next disk change

            BIT_INVERT(PIN_DENSITY);    // invert pins
            gpio_put(PIN_WPROTECT, writeProtected() ? 0 : 1);   // active low
            BIT_INVERT(PIN_DSKCHG);
            // debug("DSK CHG end");
        }

        //-------------------------------------------------
        now = millis();

        //---------------------------
        // check the button state and press duration
        handleAllButtons();

        // front panel: send the display changes, receive the key events
        panelLoop();

        // status LED - sends only when the color changes
        neopixelProcess();

        // keyboard data: to / from the host when IKBD is enabled (otherwise passed to the ST in the uart IRQ)
        ikbdProcessing();

        // new firmware after an update: confirm it once connected to host, or reboot (rollback)
        fwTrialLoop(connectedToHost);
    }
}

void setupAtnBuffers(void)
{
    // firmware report / keep alive / heartbeat
    memset(atnSendFwVersion, 0, ATN_SENDFWVERSION_LEN_TX);
    storeHeader(atnSendFwVersion, ATN_FW_VERSION, 0);
    storeWord(atnSendFwVersion + TX_HEADER_SIZE, version[0]);
    storeWord(atnSendFwVersion + TX_HEADER_SIZE + 2, version[1]);
    atnSendFwVersion[TX_HEADER_SIZE + 4] = DEV_FEATURE_FDD + DEV_FEATURE_IKBD;    // features bits - ACSI + IKBD

    // one track request
    memset(atnSendTrackRequest, 0, ATN_SENDTRACK_REQ_LEN_TX);
    storeHeader(atnSendTrackRequest, ATN_SEND_TRACK, 2);

    // all tracks request
    storeHeader(atnSendWholeImageRequest, ATN_SEND_WHOLE_IMAGE, 0);
}

void storeMacAddress(void)
{
    memset(mac, 0, 6);
    WiFi.macAddress(mac);                                   // get mac into the mac array
    memcpy(atnSendFwVersion + TX_HEADER_SIZE + 6, mac, 6);  // copy mac into fw version array
    debug("mac: %02X:%02X:%02X:%02X:%02X:%02X\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}
