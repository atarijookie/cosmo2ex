#pragma once
// types of ce_scsi_tester.ino - in a header, so the Arduino-generated prototypes see them

#include <stdint.h>

// one SCSI command
struct Xfer {
    // in
    uint8_t         id;
    const uint8_t*  cdb;
    uint8_t         cdbLen;
    uint8_t*        inBuf;      // DATA IN goes here (up to inMax, the rest is counted only)
    uint32_t        inMax;
    const uint8_t*  outBuf;     // DATA OUT comes from here (zeros past outLen)
    uint32_t        outLen;
    uint32_t        timeoutUs;

    // out
    int             err;
    uint8_t         errPhase;   // phase of the failure
    uint32_t        errPhaseBytes;
    uint8_t         firstPhase; // the first phase after selection
    uint32_t        cmdSent, inCount, outCount, parityErrors, drained;
    int             status;     // -1 = none
    int             msg;        // -1 = none
    bool            busStuck;   // BSY still held after the drain
    uint32_t        timeUs;

    // phase trace: each time the target asks (REQ) in a new phase - the bus lines then, the bytes moved in it
    #define TRACE_MAX 16
    uint8_t         trCount;
    uint8_t         trPhase[TRACE_MAX];
    uint8_t         trFirst[TRACE_MAX];         // first byte of the phase (status / message value)
    uint32_t        trBytes[TRACE_MAX];
    uint32_t        trRaw[TRACE_MAX];           // GPIO at the REQ
};
