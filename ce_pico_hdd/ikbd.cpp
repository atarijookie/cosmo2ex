#include <Ethernet.h>

#include "defs.h"
#include "connection.h"
#include "utils.h"
#include "ikbd.h"
#include "uart_tx.pio.h"
#include "uart_rx.pio.h"
#include "neopixel.h"

extern String hostIpString;
extern uint16_t hostPortIkbd;
extern volatile bool connected;              // true if connected
extern volatile bool ikbdConnected;

extern EthernetClient clientIkbd;

void logSockets(const char* where);

#define IKBD_BFR_SIZE 128
uint8_t buffer[IKBD_BFR_SIZE];

static PIO pioUartKeybRx;
static uint smUartKeybRx;
static queue_t fifoUartKeybRx;

static PIO pioUartKeybTxOrig;
static uint smUartKeybTxOrig;
static queue_t fifoUartKeybTxOrig;

static PIO pioUartKeybTx;
static uint smUartKeybTx;
static queue_t fifoUartKeybTx;

static int8_t pioIrqUartRx;

static inline bool keybTxCanSend(void)
{
    return !pio_sm_is_tx_fifo_full(pioUartKeybTx, smUartKeybTx);
}

static inline void keybTxPut(uint8_t data)
{
    uart_tx_program_putc(pioUartKeybTx, smUartKeybTx, data);
}

static volatile uint32_t fifoFullCount = 0;    // incremented in IRQ (no debug() there), reported in ikbdProcessing()

void onIkdbDisabled(void)
{
    uint8_t data;

    // ikbd not sending data (chip not present) or ikbd not enabled, but the ikbd socket is connected, then disconnect
    // if any data comming from host via socket is available, read and and drop it
    while(clientIkbd.available() > 0)
    {
        int available = clientIkbd.available();
        int readSize = MIN(available, IKBD_BFR_SIZE);
        clientIkbd.read(buffer, readSize);
    }

    // got data from KEYB_TX_ORIG? just send it back to KEYB_TX
    while(!queue_is_empty(&fifoUartKeybTxOrig))
    {
        queue_try_remove(&fifoUartKeybTxOrig, &data);
        queue_try_add(&fifoUartKeybTx, &data);
    }

    // got data from Atari? Just read it and ignore it
    while(!queue_is_empty(&fifoUartKeybRx)) {
        queue_try_remove(&fifoUartKeybRx, &data);
    }

    // got data for KEYB_TX and can send without blocking? send it
    while(!queue_is_empty(&fifoUartKeybTx) && keybTxCanSend()) {
        queue_try_remove(&fifoUartKeybTx, &data);
        keybTxPut(data);
    }
}

void onIkbdEnabled(void)
{
    int readSize;
    uint8_t data[2];

    // keep sending forwarding data around until all the sources are empty
    while(1)
    {
        // Set processing to false, and if anything has been received / sent from / to uart, then we're still processing.
        bool processing = false;

        if(!queue_is_empty(&fifoUartKeybTxOrig))     // got data from KEYB_TX_ORIG? send it to host with tag
        {
            data[0] = UARTMARK_KEYBDATA;
            queue_try_remove(&fifoUartKeybTxOrig, &data[1]);
            clientIkbd.write(data, 2);

            processing = true;  // still processing data in this loop iteration
        }

        if(!queue_is_empty(&fifoUartKeybRx))     // got data from KEYB_RX? send it to host with tag
        {
            data[0] = UARTMARK_STCMD;
            queue_try_remove(&fifoUartKeybRx, &data[1]);
            clientIkbd.write(data, 2);

            processing = true;  // still processing data in this loop iteration
        }

        if(clientIkbd.available() > 0)  // got data from host? send it to Atari
        {
            data[0] = clientIkbd.read();
            queue_try_add(&fifoUartKeybTx, &data[0]);

            processing = true;  // still processing data in this loop iteration
        }

        // got data for KEYB_TX and can send without blocking? send it
        if(!queue_is_empty(&fifoUartKeybTx) && keybTxCanSend()) {
            queue_try_remove(&fifoUartKeybTx, &data[0]);
            keybTxPut(data[0]);

            processing = true;  // still processing data in this loop iteration
        }

        // no UART needed processing in this loop, we can quit this loop now
        if(!processing) {
            break;
        }
    }
}

void ikbdConnectDisconnect(void)
{
    static uint32_t lastAttempt = 0xffff0000;   // -65k

    // the socket might have been closed by the host (e.g. ce_cores restarted) - take the real state, not just what we did last time
    if(ikbdConnected && !clientIkbd.connected()) {
        debug("ikbd - connection lost\n");
        logSockets("ikbd lost");
        ikbdConnected = false;
        clientIkbd.stop();                      // free the socket, so it can be used for the next connect
    }

    bool wanted = settings.ikbdEnabled && connected && hostPortIkbd != 0;

    if(!wanted)
    {
        // ikbd not enabled or hdd connection to host lost (host restarted?), but the ikbd socket is connected, then disconnect
        if(ikbdConnected)
        {
            debug("ikbd - disconnect (enabled: %d, hdd connected: %d)\n", settings.ikbdEnabled, connected);
            ikbdConnected = false;
            clientIkbd.stop();
        }
        return;
    }

    // ikbd is enabled, eth is connected, but our ikbd socket is NOT connected, connect now (not too often, connect() blocks)
    uint32_t now = millis();
    if(!ikbdConnected && (now - lastAttempt) >= 1000)
    {
        lastAttempt = now;

        clientIkbd.stop();                      // close socket if still open
        ikbdConnected = clientIkbd.connect(hostIpString.c_str(), hostPortIkbd);
        debug("ikbd - connect to port %d: %d (took %u ms)\n", hostPortIkbd, ikbdConnected, millis() - now);
        if(!ikbdConnected) {
            logSockets("ikbd connect failed");
        }
    }
}

void ikbdProcessing(void)
{
    if(ikbdOff) {                       // KEYB_TX carries the debug output, or the W6300 uses the IKBD pins
        return;
    }

    static uint32_t lastStatus = 0;
    static uint32_t lastRun = 0;

    uint32_t now = millis();
    if(now - lastRun < 20) {            // process only once in a while
        return;
    }
    lastRun = now;

    if((now - lastStatus) >= 1000) {    // once per second
        lastStatus = now;

        static uint32_t fifoFullReported = 0;
        uint32_t fifoFull = fifoFullCount;
        if(fifoFull != fifoFullReported) {  // some bytes from uart got dropped since last time?
            debug("ikbd fifo full, dropped %u bytes\n", fifoFull - fifoFullReported);
            fifoFullReported = fifoFull;
        }

        if(ikbdConnected) {             // if connected, send ALIVE mark and value every second
            uint8_t data[2] = {UARTMARK_ALIVE, UARTMARK_ALIVE};
            clientIkbd.write(data, 2);
        }
    }

    ikbdConnectDisconnect();

    // ikbd enabled and ikbd socket is connected? send and get data to/from host
    if(settings.ikbdEnabled && ikbdConnected) {
        onIkbdEnabled();
    } else {   // ikbd disabled or just socket not connected to host? send data directly to Atari
        onIkdbDisabled();
    }
}

// IRQ called when the pio fifo is not empty, i.e. there are some characters on the uart
static void pio_irq_func(void)
{
    // for KEYB_RX
    while(!pio_sm_is_rx_fifo_empty(pioUartKeybRx, smUartKeybRx)) {
        char c = uart_rx_program_getc(pioUartKeybRx, smUartKeybRx);
        if (!queue_try_add(&fifoUartKeybRx, &c)) {
            fifoFullCount++;
        }
    }

    // for KEYB_TX_ORIG
    while(!pio_sm_is_rx_fifo_empty(pioUartKeybTxOrig, smUartKeybTxOrig)) {
        char c = uart_rx_program_getc(pioUartKeybTxOrig, smUartKeybTxOrig);
        if (!queue_try_add(&fifoUartKeybTxOrig, &c)) {
            fifoFullCount++;
        }
    }
}

void ikbdInit(void)
{
    queue_init(&fifoUartKeybRx, 1, IKBD_BFR_SIZE);
    queue_init(&fifoUartKeybTxOrig, 1, IKBD_BFR_SIZE);
    queue_init(&fifoUartKeybTx, 1, IKBD_BFR_SIZE);

    uint offset;
    bool success;

    // The debug dongle (J1 pin 2-3 loopback) detected on boot / DEBUG_TO_IKBD - KEYB_TX carries the debug output.
    // IKBD is off completely: no UARTs (KEYB_RX would just read back the debug output), no connection to host.
    if(debugToIkbd) {
        debug("debug output on KEYB_TX (J1 pin 2) - IKBD functionality is off\n");
        return;
    }

    // W6300: GP15 = its INTn, GP22 = its RSTn - IKBD is off completely, none of GP15 / GP22 / GP27 is touched
    if(ikbdOff) {
        debug("W6300 - IKBD functionality is off\n");
        return;
    }

    // for KEYB_TX
    success = pio_claim_free_sm_and_add_program_for_gpio_range(&uart_tx_program, &pioUartKeybTx, &smUartKeybTx, &offset, PIN_KEYB_TX, 1, true);
    if(!success) { debug("HALT! Failed to claim PIO SM for UART\n"); haltWithError(LED_ERR_PIO); }
    uart_tx_program_init(pioUartKeybTx, smUartKeybTx, offset, PIN_KEYB_TX, IKBD_BAUD_RATE);

    // for KEYB_RX
    success = pio_claim_free_sm_and_add_program_for_gpio_range(&uart_rx_program, &pioUartKeybRx, &smUartKeybRx, &offset, PIN_KEYB_RX, 1, true);
    if(!success) { debug("HALT! Failed to claim PIO SM for UART\n"); haltWithError(LED_ERR_PIO); }
    uart_rx_program_init(pioUartKeybRx, smUartKeybRx, offset, PIN_KEYB_RX, IKBD_BAUD_RATE);

    // for KEYB_TX_ORIG
    success = pio_claim_free_sm_and_add_program_for_gpio_range(&uart_rx_program, &pioUartKeybTxOrig, &smUartKeybTxOrig, &offset, PIN_KEYB_TX_ORIG, 1, true);
    if(!success) { debug("HALT! Failed to claim PIO SM for UART\n"); haltWithError(LED_ERR_PIO); }
    uart_rx_program_init(pioUartKeybTxOrig, smUartKeybTxOrig, offset, PIN_KEYB_TX_ORIG, IKBD_BAUD_RATE);

    // Find a free irq
    pioIrqUartRx = pio_get_irq_num(pioUartKeybRx, 0);
    if (irq_get_exclusive_handler(pioIrqUartRx)) {
        pioIrqUartRx++;
        if (irq_get_exclusive_handler(pioIrqUartRx)) {
            debug("HALT! All IRQs are in use\n");
            haltWithError(LED_ERR_PIO);
        }
    }

    // Enable interrupt
    irq_add_shared_handler(pioIrqUartRx, pio_irq_func, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY); // Add a shared IRQ handler
    irq_set_enabled(pioIrqUartRx, true); // Enable the IRQ
    const uint irq_index = pioIrqUartRx - pio_get_irq_num(pioUartKeybRx, 0); // Get index of the IRQ

    // Set pio to tell us when the FIFO is NOT empty
    pio_set_irqn_source_enabled(pioUartKeybRx, irq_index, pio_get_rx_fifo_not_empty_interrupt_source(smUartKeybRx), true);
    pio_set_irqn_source_enabled(pioUartKeybTxOrig, irq_index, pio_get_rx_fifo_not_empty_interrupt_source(smUartKeybTxOrig), true);
}
