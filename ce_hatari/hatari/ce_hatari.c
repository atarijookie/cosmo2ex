/*
    ce_hatari.c - the CosmosEx device in Hatari (cosmo2ex/ce_hatari). Compiled into Hatari, see ../README.md.

    ACSI: the command bytes for the IDs the device has enabled are taken here instead of hdc.c. Once the command is
    complete, it goes to the device (ceDevCommand() - the ce_pico_hdd firmware, talking to the CE host); Hatari is
    stopped meanwhile. Then, as Hatari's own ACSI emulation does it:
    - DMA write: the data are taken from ST RAM at the DMA address during the command,
    - DMA read: the data wait in a buffer until the ST enables the DMA (or it's already enabled),
    - the status byte is in the HDC status register, with IRQ.
    No answer from the device (not its ID, or it gave up) = no IRQ, the ST times out as on real HW.

    Environment:
    SCSI (TT, Falcon): the CE IDs are targets on the NCR 5380 bus. The command phase ends when the device has the
    CDB (its length as the firmware counts it); then the device runs the command:
    - DATA IN: all data are collected, then the bus goes to DATA IN with them, then STATUS,
    - DATA OUT: the device announces the count (DMA_write_startWithCount()) and is paused (ceDevCommand() returns
      CE_DEV_DATA_OUT), the bus goes to DATA OUT, the Atari runs and sends the data (DMA or PIO); with the last byte
      the device continues (ceDevResume()) and gets the data,
    - STATUS / MESSAGE IN as Hatari's own SCSI emulation.
    Not answered = bus free, the Atari times out.

    Cartridge: the CE cartridge (ce_pico_cart firmware, ../include/ce_cart.h) replaces the cartridge ROM bank at
    $FA0000 - $FBFFFF. Each read goes to the device: ROM4 ($FA) gives the window (boot loader, reply block, data, IKBD
    block), ROM3 ($FB) reads are the command words. The device makes the Atari wait for its reply, see ce_cart.h.

    Environment:
      CE_DEVICE        acsi / scsi / cart - without it, Hatari is unchanged
      CE_CART_WAIT     cart: ms to wait for the reply to a frame (default 10000)
      CE_WAIT_CONNECT  ms to wait for the connection to the CE host before the emulation starts (default 5000)
      CE_TRACE         1: log each command to stderr
      + those of the device, see ../include/ce_dev.h
*/
#include "main.h"
#include "configuration.h"
#include "fdc.h"
#include "cycles.h"
#include "cycInt.h"
#include "log.h"
#include "stMemory.h"
#include "hdc.h"

#include "ce_dev.h"
#include "ce_cart.h"
#include "ce_hatari.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ACSI_TRANSFER_MIN_CYCLES    1000    /* as in hdc.c */
#define CMD_TIMEOUT_MS              30000

static bool ceTrace;

static struct {
    bool active;                /* CE on ACSI */
    bool mine;                  /* the current command is for CE */
    int count;                  /* command bytes received - also for commands not for CE, for the A1 quirk below */
    int len;                    /* command length */
    uint8_t bytes[16];
    int target;

    uint32_t dmaAddr;           /* DMA address at the end of the command */
    uint32_t writeOffset;       /* DMA write: bytes taken from ST RAM */
    bool dmaError;

    uint8_t* readBuf;           /* DMA read: data from the device, till the ST enables the DMA */
    uint32_t readBufSize;
    uint32_t readLen;
    bool readPending;
} acsi;

/*-----------------------------------------------------------------------*/
static int envInt(const char* name, int def)
{
    const char* v = getenv(name);
    return (v && *v) ? atoi(v) : def;
}

static void waitForConnectionOf(int (*isConfigured)(void), int (*isConnected)(void), int ids)
{
    int waitMs = envInt("CE_WAIT_CONNECT", 5000);

    for (int i = 0; i < waitMs / 10 && !isConfigured(); i++)
        usleep(10 * 1000);

    Log_Printf(LOG_INFO, "CE: %s, enabled IDs: %02x\n",
               isConfigured() ? "connected to the CE host" :
               (isConnected() ? "connected to the CE host, but NO CONFIG from it yet" : "NOT connected to the CE host"),
               ids >= 0 ? ids : ceDevEnabledIds());
}

static void waitForConnection(void)
{
    waitForConnectionOf(ceDevIsConfigured, ceDevIsConnected, -1);
}

/*-----------------------------------------------------------------------*/
/* DMA callbacks - on the emulator thread, while ceDevCommand() waits */

static int toAtari(void* ctx, const uint8_t* data, uint32_t len)
{
    (void) ctx;

    if (acsi.readLen + len > acsi.readBufSize) {
        uint32_t newSize = (acsi.readLen + len + 0xffff) & ~0xffffu;
        uint8_t* p = realloc(acsi.readBuf, newSize);
        if (!p)
            return 0;
        acsi.readBuf = p;
        acsi.readBufSize = newSize;
    }

    memcpy(acsi.readBuf + acsi.readLen, data, len);
    acsi.readLen += len;
    return 1;
}

static int fromAtari(void* ctx, uint8_t* data, uint32_t len)
{
    (void) ctx;
    uint32_t addr = acsi.dmaAddr + acsi.writeOffset;

    if (!STMemory_CheckAreaType(addr, len, ABFLAG_RAM | ABFLAG_ROM)) {
        Log_Printf(LOG_WARN, "CE: DMA write from invalid RAM range 0x%x+%u\n", addr, len);
        acsi.dmaError = true;
        return 0;
    }

    memcpy(data, &STRam[addr], len);
    acsi.writeOffset += len;
    return 1;
}

/*-----------------------------------------------------------------------*/
bool CeHatari_AcsiInit(void)
{
    const char* dev = getenv("CE_DEVICE");

    if (acsi.active)
        return true;

    if (!dev || strcmp(dev, "acsi") != 0)
        return false;

    ceTrace = envInt("CE_TRACE", 0) != 0;

    if (!ceDevStart(CE_DEV_IF_ACSI)) {
        Log_Printf(LOG_ERROR, "CE: device didn't start\n");
        return false;
    }

    acsi.active = true;
    waitForConnection();
    return true;
}

/* length of the ACSI command - the same as getCmdLengthFromCmdBytesAcsi() in ce_pico_hdd/command_handling.cpp */
static int acsiCmdLength(void)
{
    if ((acsi.bytes[0] & 0x1f) != 0x1f)
        return 6;

    if (acsi.count < 2)
        return 7;                       /* not known yet, at least this */

    switch ((acsi.bytes[1] & 0xe0) >> 5) {
        case 1:
        case 2:  return 11;
        case 5:  return 13;
        default: return 7;
    }
}

/* DMA read data to ST RAM - when the DMA is enabled for reading from the HDC; as Acsi_DmaTransfer() in hdc.c */
static bool acsiDoDmaRead(void)
{
    uint16_t mode = FDC_DMA_GetMode();

    if ((mode & 0xc0) != 0x00)          /* DMA not for HDC / not enabled yet - wait for it */
        return false;

    if (mode & 0x100) {
        Log_Printf(LOG_WARN, "CE: DMA direction (write) doesn't match the data from the device (read)\n");
        return false;
    }

    uint32_t addr = FDC_GetDMAAddress();

    if (!STMemory_SafeCopy(addr, acsi.readBuf, acsi.readLen, "CE ACSI DMA"))
        acsi.dmaError = true;

    FDC_WriteDMAAddress(addr + acsi.readLen);
    acsi.readPending = false;

    FDC_SetDMAStatus(acsi.dmaError);
    FDC_ClearHdcIRQ();
    CycInt_AddRelativeInterrupt(ACSI_TRANSFER_MIN_CYCLES, INT_CPU_CYCLE, INTERRUPT_HDC_ACSI);
    return true;
}

static void acsiTrace(int result)
{
    char hex[16 * 3 + 1];
    for (int i = 0; i < acsi.len; i++)
        sprintf(hex + i * 3, "%02x ", acsi.bytes[i]);

    fprintf(stderr, "[ce-acsi] ID %d: %s-> ", acsi.target, hex);

    if (result >= 0)
        fprintf(stderr, "status %02x", result);
    else
        fprintf(stderr, "%s", result == CE_DEV_NO_RESPONSE ? "no response" : (result == CE_DEV_TIMEOUT ? "timeout" : "busy"));

    if (acsi.readLen)
        fprintf(stderr, ", read %u B", acsi.readLen);
    if (acsi.writeOffset)
        fprintf(stderr, ", write %u B", acsi.writeOffset);

    fprintf(stderr, " (DMA 0x%06x)\n", acsi.dmaAddr);
}

static void acsiExecute(short int* status)
{
    CeDevDma dma = { NULL, toAtari, fromAtari };

    acsi.dmaAddr = FDC_GetDMAAddress();
    acsi.writeOffset = 0;
    acsi.readLen = 0;
    acsi.readPending = false;
    acsi.dmaError = false;

    int result = ceDevCommand(acsi.target, acsi.bytes, acsi.len, &dma, CMD_TIMEOUT_MS);

    if (ceTrace)
        acsiTrace(result);

    if (result < 0)                     /* no answer - no IRQ, the ST times out */
        return;

    *status = result;

    if (acsi.writeOffset)
        FDC_WriteDMAAddress(acsi.dmaAddr + acsi.writeOffset);

    if (acsi.readLen) {
        acsi.readPending = true;
        acsiDoDmaRead();                /* DMA already enabled? then now, otherwise in CeHatari_AcsiDmaTransfer() */
    }

    FDC_SetDMAStatus(acsi.dmaError);
    FDC_SetIRQ(FDC_IRQ_SOURCE_HDC);
}

/* Called for each byte written to the HDC command register. As in Acsi_WriteCommandByte(): A1 = 0 starts a new
 * command, but not on the 2nd byte - some drivers rely on that. */
bool CeHatari_AcsiWriteCommandByte(int addr, uint8_t byte, short int* status)
{
    if (!acsi.active)
        return false;

    if ((addr & 2) == 0 && acsi.count != 1) {
        acsi.count = 0;
        acsi.readPending = false;
        acsi.target = (byte >> 5) & 7;
        acsi.mine = (ceDevEnabledIds() & (1 << acsi.target)) != 0;

        if (ceTrace && !acsi.mine)
            fprintf(stderr, "[ce-acsi] ID %d: %02x... - not for CE\n", acsi.target, byte);
    }

    if (!acsi.mine) {                   /* Hatari's own ACSI devices - counted only when there is one on this ID,
                                           as in HDC_WriteCommandPacket(), so the A1 quirk works the same */
        if (ConfigureParams.Acsi[acsi.target].bUseDevice)
            acsi.count++;
        return false;
    }

    FDC_ClearHdcIRQ();

    if (acsi.count < (int) sizeof(acsi.bytes))
        acsi.bytes[acsi.count] = byte;
    acsi.count++;
    acsi.len = acsiCmdLength();

    if (acsi.count < acsi.len) {        /* next byte, please */
        FDC_SetDMAStatus(false);
        FDC_SetIRQ(FDC_IRQ_SOURCE_HDC);
        return true;
    }

    if (acsi.count == acsi.len)
        acsiExecute(status);

    return true;
}

/* Called when the ST enables the DMA for the HDC */
bool CeHatari_AcsiDmaTransfer(void)
{
    if (!acsi.active || !acsi.readPending)
        return false;

    acsiDoDmaRead();
    return true;
}

/*=======================================================================*/
/* SCSI */

#define PHASE_FREE      (-1)
#define PHASE_DATA_OUT  0
#define PHASE_DATA_IN   1
#define PHASE_COMMAND   2
#define PHASE_STATUS    3

static struct {
    bool active;                /* CE on SCSI */
    bool paused;                /* the device waits for DATA OUT */
    int target;
    int cdbLen;
    uint8_t cdb[16];
    uint32_t outPos;            /* DATA OUT: given to the device */
    uint32_t outTotal;          /* bytes since the start of the command - for the trace */
    uint32_t inTotal;
} scsi;

bool CeHatari_ScsiInit(void)
{
    const char* dev = getenv("CE_DEVICE");

    if (scsi.active)
        return true;

    if (!dev || strcmp(dev, "scsi") != 0)
        return false;

    ceTrace = envInt("CE_TRACE", 0) != 0;

    if (!ceDevStart(CE_DEV_IF_SCSI)) {
        Log_Printf(LOG_ERROR, "CE: device didn't start\n");
        return false;
    }

    scsi.active = true;
    waitForConnection();
    return true;
}

bool CeHatari_ScsiIsMine(int id)
{
    return scsi.active && id >= 0 && id < 8 && (ceDevEnabledIds() & (1 << id));
}

/* CDB length - as getCmdLengthFromCmdBytesScsi() in ce_pico_hdd/command_handling.cpp */
static int scsiCdbLength(uint8_t opcode)
{
    switch (opcode >> 5) {
        case 1: case 2: return 10;
        case 4:         return 16;
        case 5:         return 12;
        default:        return 6;
    }
}

static bool busBufferFit(SCSI_CTRLR* bus, uint32_t size)
{
    if ((uint32_t) bus->buffer_size >= size)
        return true;

    uint32_t newSize = (size + 0xffff) & ~0xffffu;
    uint8_t* p = realloc(bus->buffer, newSize);
    if (!p)
        return false;

    bus->buffer = p;
    bus->buffer_size = newSize;
    return true;
}

static int scsiToAtari(void* ctx, const uint8_t* data, uint32_t len)
{
    SCSI_CTRLR* bus = ctx;

    if (!busBufferFit(bus, bus->data_len + len))
        return 0;

    memcpy(bus->buffer + bus->data_len, data, len);
    bus->data_len += len;
    scsi.inTotal += len;
    return 1;
}

static int scsiFromAtari(void* ctx, uint8_t* data, uint32_t len)
{
    SCSI_CTRLR* bus = ctx;

    if (scsi.outPos + len > (uint32_t) bus->offset) {      /* more than the Atari sent */
        Log_Printf(LOG_WARN, "CE: SCSI device wants %u B more than the DATA OUT phase had\n", len);
        return 0;
    }

    memcpy(data, bus->buffer + scsi.outPos, len);
    scsi.outPos += len;
    return 1;
}

static int scsiWriteStart(void* ctx, uint32_t total)
{
    SCSI_CTRLR* bus = ctx;

    if (!busBufferFit(bus, total))
        return 1;               /* go on - the device then fails on the data */

    bus->data_len = total;      /* DATA OUT: collect total bytes, then ceDevResume() */
    bus->offset = 0;
    scsi.outPos = 0;
    scsi.outTotal += total;
    return 0;
}

static void scsiTrace(int result)
{
    char hex[16 * 3 + 1];
    for (int i = 0; i < scsi.cdbLen; i++)
        sprintf(hex + i * 3, "%02x ", scsi.cdb[i]);

    fprintf(stderr, "[ce-scsi] ID %d: %s-> ", scsi.target, hex);

    if (result >= 0)
        fprintf(stderr, "status %02x", result);
    else
        fprintf(stderr, "%s", result == CE_DEV_NO_RESPONSE ? "no response" : (result == CE_DEV_TIMEOUT ? "timeout" : "busy"));

    if (scsi.inTotal)
        fprintf(stderr, ", read %u B", scsi.inTotal);
    if (scsi.outTotal)
        fprintf(stderr, ", write %u B", scsi.outTotal);

    fprintf(stderr, "\n");
}

/* ceDevCommand() / ceDevResume() result -> next bus phase */
static int scsiAfterDevice(SCSI_CTRLR* bus, struct scsi_data* sd, int result)
{
    if (result == CE_DEV_DATA_OUT) {
        scsi.paused = true;
        sd->direction = 1;
        return PHASE_DATA_OUT;
    }

    scsi.paused = false;

    if (ceTrace)
        scsiTrace(result);

    if (result < 0)             /* no answer - the Atari times out */
        return PHASE_FREE;

    bus->status = result;
    bus->offset = 0;

    if (bus->data_len > 0) {    /* data for the Atari collected - DATA IN, then STATUS */
        sd->direction = -1;
        return PHASE_DATA_IN;
    }

    return PHASE_STATUS;
}

static struct scsi_data* scsiSd;     /* the target of the paused command */

int CeHatari_ScsiCommandByte(void* busPtr, struct scsi_data* sd, int id, uint8_t byte)
{
    SCSI_CTRLR* bus = busPtr;

    if (bus->offset == 0 && scsi.paused) {      /* new command while one waits for its data - the Atari gave up */
        ceDevAbort();
        scsi.paused = false;
    }

    if (bus->offset < (int) sizeof(sd->cmd))
        sd->cmd[bus->offset] = byte;
    bus->offset++;

    int len = scsiCdbLength(sd->cmd[0]);
    if (bus->offset < len)
        return PHASE_COMMAND;

    sd->cmd_len = len;
    scsi.target = id;
    scsi.cdbLen = len;
    memcpy(scsi.cdb, sd->cmd, len);
    scsi.inTotal = 0;
    scsi.outTotal = 0;
    scsiSd = sd;

    bus->status = 0;
    bus->data_len = 0;
    bus->offset = 0;

    CeDevDma dma = { bus, scsiToAtari, scsiFromAtari, scsiWriteStart };
    int result = ceDevCommand(id, sd->cmd, len, &dma, CMD_TIMEOUT_MS);
    return scsiAfterDevice(bus, sd, result);
}

int CeHatari_ScsiDataOutByte(void* busPtr, uint8_t byte)
{
    SCSI_CTRLR* bus = busPtr;

    if (!scsi.paused || bus->offset >= bus->data_len)   /* not expected - ignore, stay */
        return PHASE_DATA_OUT;

    bus->buffer[bus->offset++] = byte;

    if (bus->offset < bus->data_len)
        return PHASE_DATA_OUT;

    bus->data_len = 0;          /* data for the Atari of this command - none so far in DATA OUT commands */
    CeDevDma dma = { bus, scsiToAtari, scsiFromAtari, scsiWriteStart };
    int result = ceDevResume(&dma, CMD_TIMEOUT_MS);
    bus->offset = 0;
    return scsiAfterDevice(bus, scsiSd, result);
}

void CeHatari_ScsiBusReset(void)
{
    if (scsi.paused) {
        ceDevAbort();
        scsi.paused = false;
        if (ceTrace)
            fprintf(stderr, "[ce-scsi] bus reset during DATA OUT - command dropped\n");
    }
}

/*=======================================================================*/
/* Cartridge */

static bool cartActive;

bool CeHatari_CartInit(void)
{
    const char* dev = getenv("CE_DEVICE");

    if (cartActive)
        return true;

    if (!dev || strcmp(dev, "cart") != 0)
        return false;

    if (!ceCartStart()) {
        Log_Printf(LOG_ERROR, "CE: cartridge didn't start\n");
        return false;
    }

    cartActive = true;
    waitForConnectionOf(ceCartIsConfigured, ceCartIsConnected, 0);
    return true;
}

uint32_t CeHatari_CartRead(uint32_t addr, int size)
{
    uint32_t off = addr & 0x1ffff;      /* from $FA0000 - 128 kB aligned */

    if (size == 4)
        return ((uint32_t) ceCartRead(off) << 16) | ceCartRead(off + 2);

    uint16_t w = ceCartRead(off);
    if (size == 2)
        return w;

    return (off & 1) ? (w & 0xff) : (w >> 8);
}
