/*
    ce_hatari.h - the CosmosEx device in Hatari, called from the hooks in Hatari (patches/). See ../README.md.
*/
#ifndef CE_HATARI_H
#define CE_HATARI_H

#include <stdbool.h>
#include <stdint.h>

bool CeHatari_AcsiInit(void);                                               /* hdc.c HDC_Init() - true: CE on ACSI */
bool CeHatari_AcsiWriteCommandByte(int addr, uint8_t byte, short int* status); /* true: byte was for CE */
bool CeHatari_AcsiDmaTransfer(void);                                        /* true: DMA was for CE */

/* SCSI (ncr5380.c). The target side of the bus for the CE IDs: the functions return the next bus phase, as the
 * SCSI_SIGNAL_PHASE_* values of ncr5380.c (DATA OUT 0, DATA IN 1, COMMAND 2, STATUS 3, bus free -1). */
struct scsi_data;
bool CeHatari_ScsiInit(void);                                               /* Ncr5380_Init() - true: CE on SCSI */
bool CeHatari_ScsiIsMine(int id);                                           /* the device answers on this ID */
int  CeHatari_ScsiCommandByte(void* bus, struct scsi_data* sd, int id, uint8_t byte); /* COMMAND phase byte */
int  CeHatari_ScsiDataOutByte(void* bus, uint8_t byte);                     /* DATA OUT phase byte */
void CeHatari_ScsiBusReset(void);                                           /* RST / chip reset */

/* Cartridge (cpu/memory.c): the CE cartridge bank at $FA0000 - $FBFFFF */
bool CeHatari_CartInit(void);                                               /* memory map - true: map the CE bank */
uint32_t CeHatari_CartRead(uint32_t addr, int size);                        /* read of 1, 2 or 4 bytes */

/* Scripted keyboard / mouse input (ce_input.c, CE_INPUT=<file>) - video.c, each VBL */
void CeInput_Vbl(void);

#endif
