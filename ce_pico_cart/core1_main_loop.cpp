#include <Arduino.h>

#include "pico/flash.h"

#include "defs.h"
#include "utils.h"
#include "ipc.h"
#include "led.h"
#include "cart_bus.h"
#include "cart_protocol.h"
#include "ikbd_cart.h"

// Core 1 - the cartridge bus. The bus cycles themselves are answered by PIO + DMA (cart_bus.cpp) without the CPU, so
// core 1 sets them up and handles the commands the Atari sends through ROM3 (cart_protocol.cpp).
//
// Now (TODO.md step 3): serves the test cartridge (cart_image/cart_test.s) - the bus test (pattern), the protocol test
// (ECHO frames, a bad checksum, INFO) and CE commands through the host (TEST_READ / TEST_WRITE).

volatile bool core1running = false;
extern volatile bool connected;

void core1_setup(void)
{
    flash_safe_execute_core_init();     // for flash_safe_execute() / EEPROM writes of core 0 - core 1 gets paused then
                                        // (the bus keeps working, PIO + DMA serve it from RAM)

    debug("CORE 1 setup\n");

    cartBusFillTestImage();             // before the bus starts - the Atari may read it right away
    ikbdCartInit();                     // the IKBD block - after the fill, which clears the window

    if(!cartBusInit()) {
        haltWithError(LED_ERR_PIO);
    }

    cartProtocolInit();
}

void core1_main_loop(void)
{
    core1_setup();

    uint32_t lastSendFwTime = millis();

    debug("CORE 1 main\n");
    core1running = true;

    while(1)
    {
        cartProtocolPoll();

        uint32_t now = millis();

        // If connected, keep sending SEND_FW_VER - the host's keep-alive. Not while a CE command runs: the host may be
        // reading the write data of it from the same socket (between the parts of a multi-part write the Pico waits for
        // the Atari) - the FW version message got into the middle of the data, the host saw it as data (E_CRC).
        if((now - lastSendFwTime) >= 1000 && !cartProtocolCeBusy()) {
            lastSendFwTime = now;
            cartProtocolLogStats();

            if(connected) {
                IPCbuffer* bfr = ipcGetFreeBuffer(0, CMD_TIMEOUT_SHORT);
                if(bfr) {
                    ipcSetBufferAndPutToFifo(bfr, 0, STATE_SEND_FW_VER, 0, NULL, 0);
                }
            }
        }

        cartProtocolHostPoll();         // data / status / write requests from the host for the running PROTO_CMD_CE
        cartProtocolCeProcess();
    }
}
