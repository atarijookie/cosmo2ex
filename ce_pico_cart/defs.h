#ifndef DEFS_H_
#define DEFS_H_

#include <Arduino.h>

#define LOG_MORE    1

// Debug output - the v40_pico_cart board has no free GPIO for a UART:
// LOG_USB: USB CDC of the module (Tools - USB Stack: "Pico SDK"), 115200 or anything - the default.
// LOG_LED: 115200 8N1 serial on the LED pin (GP25) of the W6100-EVB-Pico - needs a wire soldered to it, the status LED
//          is off then.
#define LOG_USB     1
// #define LOG_LED     1

#if defined(LOG_USB) || defined(LOG_LED)
    #define LOG_QUEUED  1       // core 1 puts its debug output into a queue, core 0 sends it (debugFromQueue())
#endif

#ifndef MIN
    #define MIN(X,Y)    ((X < Y) ? X : Y)
#endif

#ifndef MAX
    #define MAX(X,Y)    ((X > Y) ? X : Y)
#endif

#define DEV_FEATURE_CART    16      // CE on the cartridge port - the host maps any ID to the CE one (ce_cores HDD_IF_CART)
#define DEV_FEATURE_IKBD    8
#define DEV_FEATURE_FDD     4
#define DEV_FEATURE_SCSI    2
#define DEV_FEATURE_ACSI    1

#define CMD_TIMEOUT_SECS_PER_MB 3
#define CMD_TIMEOUT_ONESECOND   1000
#define CMD_TIMEOUT_SHORT       (CMD_TIMEOUT_ONESECOND / 2)     // this period will be 0.5 second
#define CMD_TIMEOUT_LONG        (CMD_TIMEOUT_ONESECOND * 3)     // this period will be 3.0 second

// commands sent from device to host
#define ATN_FW_VERSION                      0x01                                // followed by string with FW version (length: 4 uint16_ts - cmd, v[0], v[1], 0)
#define ATN_ACSI_COMMAND                    0x02
// #define ATN_READ_MORE_DATA                  0x03
#define ATN_WRITE_MORE_DATA                 0x04
// #define ATN_GET_STATUS                      0x05
#define ATN_FW_INFO                         0x0a    // identity, size + MD5 of the running image, FS position - once per connection, see fw_update.cpp
#define ATN_FW_UPDATE_STATUS                0x0b    // answer to each CMD_FW_UPDATE_* - see fw_update.cpp

// commands sent from host to device
#define CMD_ACSI_CONFIG                     0x10
#define CMD_DATA_WRITE                      0x20
#define CMD_DATA_READ_WITH_STATUS           0x30
#define CMD_SEND_STATUS                     0x40
#define CMD_DATA_READ_WITHOUT_STATUS        0x50
#define CMD_FLOPPY_CONFIG                   0x70
#define CMD_FLOPPY_SWITCH                   0x80
#define CMD_DATA_MARKER                     0xda
#define CMD_LED_COLORS                      0xe0    // neopixel colors while running: ACSI R, G, B, SCSI R, G, B (6 B), from the web UI

// firmware update (OTA) from the web UI - see fw_update.cpp; the device answers each with ATN_FW_UPDATE_STATUS
#define CMD_FW_UPDATE_START                 0xf0    // image size (4 B), MD5 of the image (16 B)
#define CMD_FW_UPDATE_DATA                  0xf1    // offset (4 B), data (max FWU_CHUNK_MAX B)
#define CMD_FW_UPDATE_END                   0xf2    // check identity, layout, MD5, then reboot into the OTA stub
#define CMD_FW_UPDATE_ABORT                 0xf3

// ACSI only - for the SLM laser printer emulation on host (ce_cores/hdd/slm/)
#define CMD_PIO_READ                        0x90    // send the payload bytes to ST with CS / INT handshake (status + EXTENDED STATUS PHASE), then wait for next command
#define CMD_PIO_WRITE                       0xc0    // get N bytes from ST with CS / INT handshake (EXTENDED COMMAND PHASE), sent to host as on DMA write
#define CMD_DATA_WRITE_PACED                0xd0    // DMA write in printer scan line bursts, see onDataWritePaced()
#define DATA_WRITE_PACED_PAYLOAD_SIZE       16

// these states define if the device should get command or transfer data
#define STATE_GET_COMMAND                       0
// #define STATE_SEND_COMMAND                   1
#define STATE_WAIT_COMMAND_RESPONSE             2
#define STATE_DATA_READ_WITH_STATUS             3
#define STATE_DATA_READ_WITHOUT_STATUS          4
#define STATE_DATA_WRITE                        5
#define STATE_WAIT_FOR_STATUS_ARRIVAL           6
#define STATE_READ_STATUS                       7

#define STATE_SEND_FW_VER                       10
#define STATE_SEND_WRITE_MORE_DATA              11
#define STATE_DATA_READ                         12
#define STATE_PIO_READ                          13
#define STATE_PIO_WRITE                         14
#define STATE_DATA_WRITE_PACED                  15

///////////////////////////

#define ATN_VARIABLE_LEN                0xffff

#define TX_HEADER_SIZE                  10
#define ATN_SENDFWVERSION_LEN_TX        (TX_HEADER_SIZE + 12)
#define ATN_SENDACSICOMMAND_LEN_TX      (TX_HEADER_SIZE + 14)

///////////////////////////
// pins of the v40_pico_cart board (devices/v40_pico_cart) - SidecarT-style shared bus on the Atari cartridge port

#define PIN_BUS_BASE        0       // GP0..GP15 = RW0..RW15: address in (READ L) or data out (WRITE L)
                                    // address: RW0 = /UDS (as A0), RW1..RW15 = A1..A15; data: RW0..RW15 = D0..D15
#define BUS_PIN_COUNT       16
#define PIN_ROM4            22      // in  - /ROM4 ($FA0000 - $FAFFFF) through IC4 (always enabled)
#define PIN_ROM3            26      // in  - /ROM3 ($FB0000 - $FBFFFF) through IC4
#define PIN_READ            27      // out - /READ:  OE of IC2 + IC3 (Atari address -> RW), 10k pull-up
#define PIN_WRITE           28      // out - /WRITE: OE of IC5 + IC6 (RW -> Atari data),   10k pull-up
                                    // PIN_READ + PIN_WRITE must stay consecutive - they are the 2 side-set pins of the PIO

#define PIN_STATUS_LED             25      // the LED of the W6100-EVB-Pico (status, or LOG_LED debug output)
#define PIN_DEBUG_TX_LED    PIN_STATUS_LED

// GP16..GP21 are the W6100 on the module (SPI0 + reset + int) - Ethernet.init(17)

#define BIT_IS_H(PIN)   (gpio_get(PIN) != 0)
#define BIT_IS_L(PIN)   (gpio_get(PIN) == 0)
#define BIT_LEVEL(PIN)  ( (gpio_get(PIN) == 0) ? 0 : 1)

#define BIT_SET(PIN)    gpio_put(PIN, true)
#define BIT_CLR(PIN)    gpio_put(PIN, false)

#endif /* DEFS_H_ */
