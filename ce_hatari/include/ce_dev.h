/*
    ce_dev - the CosmosEx device (ce_pico_hdd firmware, built for the host) as a library for an emulator.

    The firmware runs as on the pico: core 0 (network, host connection) and core 1 (bus) are two threads. The bus side
    of core 1 is replaced by ceDevCommand(): the emulator hands over one whole command, and is called back for each
    data transfer (DMA read / write) on its own thread, while the device waits. It returns when the device sends the
    status byte. So the emulated machine is stopped for the whole command, including the round trip to the CE host.

    Configuration - environment variables, see the README.md: CE_HOST, CE_MAC, CE_IDS, CE_IP, CE_LOG, CE_DEBUG.
*/
#ifndef __CE_DEV_H__
#define __CE_DEV_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CE_DEV_IF_ACSI          0
#define CE_DEV_IF_SCSI          1

// ceDevCommand() results other than the status byte (0..255)
#define CE_DEV_NO_RESPONSE      (-1)    // not an enabled ID, or the device gave up on the command (no status byte)
#define CE_DEV_TIMEOUT          (-2)    // no status byte within timeoutMs
#define CE_DEV_BUSY             (-3)    // another command in progress, or not started
#define CE_DEV_DATA_OUT         (-4)    // paused: the device waits for data from the Atari, see writeStart

typedef struct {
    void* ctx;

    // DMA read: the device sends len bytes to the Atari. Return 1 when taken, 0 when the Atari doesn't take them
    // (e.g. DMA count reached) - the device then stops the transfer as on a bus timeout.
    int (*toAtari)(void* ctx, const uint8_t* data, uint32_t len);

    // DMA write: the device wants len bytes from the Atari. Return 1 when filled, 0 on failure.
    int (*fromAtari)(void* ctx, uint8_t* data, uint32_t len);

    // DMA write of total bytes starts (SCSI only - the DATA OUT phase). NULL or return 1: go on, fromAtari() follows.
    // Return 0: pause - ceDevCommand() / ceDevResume() returns CE_DEV_DATA_OUT, the device waits till ceDevResume()
    // (data are here - fromAtari() follows) or ceDevAbort(). For a bus where the Atari moves the data only after the
    // target switched the phase, so the emulated machine has to run meanwhile.
    int (*writeStart)(void* ctx, uint32_t total);
} CeDevDma;

// Start the device threads. Once per process - next calls just return the state. interfaceType: CE_DEV_IF_ACSI or CE_DEV_IF_SCSI (the variant strap).
int ceDevStart(int interfaceType);

int ceDevIsConnected(void);             // connected to the CE host
int ceDevIsConfigured(void);            // connected, and the host sent the config (enabled IDs) - commands can go
uint8_t ceDevEnabledIds(void);          // bit mask of the IDs the device answers - from the host after connecting

// One command. id: the target ID. bytes: the command bytes as on the bus - ACSI: 1st byte with the ID in its top
// 3 bits, ICD commands with the 0x1f prefix; SCSI: the CDB. Returns the status byte, or CE_DEV_* < 0.
int ceDevCommand(int id, const uint8_t* bytes, int len, const CeDevDma* dma, int timeoutMs);

// Continue the command paused with CE_DEV_DATA_OUT. Returns as ceDevCommand().
int ceDevResume(const CeDevDma* dma, int timeoutMs);

// Drop the command in progress (paused one) - the Atari gave up, bus reset. The device sees a failed transfer.
void ceDevAbort(void);

#ifdef __cplusplus
}
#endif

#endif
