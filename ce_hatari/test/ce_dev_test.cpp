// ce_dev_test - the device without the emulator: start it, send a few commands, print what came back.
//
//   build/ce_dev_test [acsi|scsi]
//
// 1. right after the start (not connected yet): READ of sector 0 / 1 - the boot status sectors from boot_status.cpp
// 2. waits for the connection to the CE host (discovery + TCP, as the real device)
// 3. for each enabled ID: TEST UNIT READY, INQUIRY, READ CAPACITY (SCSI) and READ of sector 0 - answered by the host
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <vector>

#include "ce_dev.h"

static bool isAcsi = true;
static int failures = 0;

struct Dma {
    std::vector<uint8_t> in;        // data from device
    std::vector<uint8_t> out;       // data to device
    size_t outPos = 0;
};

static int toAtari(void* ctx, const uint8_t* data, uint32_t len)
{
    Dma* d = (Dma*) ctx;
    d->in.insert(d->in.end(), data, data + len);
    return 1;
}

static int fromAtari(void* ctx, uint8_t* data, uint32_t len)
{
    Dma* d = (Dma*) ctx;
    for(uint32_t i = 0; i < len; i++) {
        data[i] = (d->outPos < d->out.size()) ? d->out[d->outPos++] : 0;
    }
    return 1;
}

static void hexdump(const std::vector<uint8_t>& v, size_t maxLen)
{
    size_t n = v.size() < maxLen ? v.size() : maxLen;

    for(size_t i = 0; i < n; i += 16) {
        printf("      %04zx: ", i);
        for(size_t j = i; j < i + 16; j++) {
            if(j < n) printf("%02x ", v[j]);
            else      printf("   ");
        }
        printf(" ");
        for(size_t j = i; j < i + 16 && j < n; j++) {
            printf("%c", (v[j] >= 32 && v[j] < 127) ? v[j] : '.');
        }
        printf("\n");
    }
}

static const char* resultText(int r)
{
    static char tmp[32];
    switch(r) {
        case CE_DEV_NO_RESPONSE:    return "NO RESPONSE";
        case CE_DEV_TIMEOUT:        return "TIMEOUT";
        case CE_DEV_BUSY:           return "BUSY";
    }
    snprintf(tmp, sizeof(tmp), "status %02x", r);
    return tmp;
}

// cdb: SCSI CDB. On ACSI: 6 byte commands get the ID into byte 0, longer ones are sent in ICD form (0x1f prefix).
static int command(const char* name, int id, const uint8_t* cdb, int cdbLen, size_t dumpLen, std::vector<uint8_t>* data = NULL)
{
    uint8_t bytes[20];
    int len = 0;

    if(isAcsi) {
        if(cdbLen == 6) {
            memcpy(bytes, cdb, 6);
            bytes[0] = (id << 5) | (cdb[0] & 0x1f);
            len = 6;
        } else {
            bytes[0] = (id << 5) | 0x1f;
            memcpy(bytes + 1, cdb, cdbLen);
            len = cdbLen + 1;
        }
    } else {
        memcpy(bytes, cdb, cdbLen);
        len = cdbLen;
    }

    Dma d;
    CeDevDma dma = { &d, toAtari, fromAtari };

    int r = ceDevCommand(id, bytes, len, &dma, 10000);
    printf("  ID %d %-18s -> %s, %zu bytes\n", id, name, resultText(r), d.in.size());

    if(dumpLen) {
        hexdump(d.in, dumpLen);
    }

    if(data) {
        *data = d.in;
    }

    return r;
}

int main(int argc, char** argv)
{
    isAcsi = !(argc > 1 && strcmp(argv[1], "scsi") == 0);

    printf("ce_dev_test - %s\n", isAcsi ? "ACSI" : "SCSI");

    if(!ceDevStart(isAcsi ? CE_DEV_IF_ACSI : CE_DEV_IF_SCSI)) {
        printf("FAIL: device didn't start\n");
        return 1;
    }

    // 1. not connected yet - boot status sectors of the lowest enabled ID
    uint8_t ids = ceDevEnabledIds();
    int bootId = __builtin_ctz(ids);

    printf("\nbefore the connection (enabled IDs %02x) - boot status:\n", ids);

    if(!ceDevIsConnected()) {
        const uint8_t read0[6] = { 0x08, 0, 0, 0, 1, 0 };
        const uint8_t read1[6] = { 0x08, 0, 0, 1, 1, 0 };
        std::vector<uint8_t> d;

        int r = command("READ sector 0", bootId, read0, 6, 32, &d);
        if(r != 0 || d.size() != 512) {
            printf("  FAIL: expected status 00 and 512 bytes\n");
            failures++;
        }

        r = command("READ sector 1", bootId, read1, 6, 64, &d);
        if(r != 0 || d.size() != 512 || memcmp(d.data(), "CE2XSTAT", 8) != 0) {
            printf("  FAIL: expected status 00, 512 bytes starting with CE2XSTAT\n");
            failures++;
        }
    } else {
        printf("  (already connected, skipped)\n");
    }

    // 2. connection to host
    printf("\nwaiting for the connection to the CE host...\n");
    for(int i = 0; i < 300 && !ceDevIsConnected(); i++) {
        usleep(100 * 1000);
    }

    if(!ceDevIsConnected()) {
        printf("FAIL: not connected to the CE host within 30 s\n");
        return 1;
    }

    sleep(2);       // the host sends the ACSI config right after the connection
    ids = ceDevEnabledIds();
    printf("connected, enabled IDs from host: %02x\n\n", ids);

    // 3. commands answered by the host
    for(int id = 0; id < 8; id++) {
        if(!(ids & (1 << id))) {
            continue;
        }

        const uint8_t tur[6]      = { 0x00, 0, 0, 0, 0, 0 };
        const uint8_t inquiry[6]  = { 0x12, 0, 0, 0, 36, 0 };
        const uint8_t readCap[10] = { 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        const uint8_t read0[6]    = { 0x08, 0, 0, 0, 1, 0 };

        command("TEST UNIT READY", id, tur, 6, 0);

        std::vector<uint8_t> d;
        if(command("INQUIRY", id, inquiry, 6, 36, &d) < 0) {
            failures++;
        }

        command("READ CAPACITY", id, readCap, 10, 8);
        command("READ sector 0", id, read0, 6, 64);
        command("TEST UNIT READY", id, tur, 6, 0);
        printf("\n");
    }

    // a disabled ID must not answer
    for(int id = 0; id < 8; id++) {
        if(!(ids & (1 << id))) {
            const uint8_t tur[6] = { 0x00, 0, 0, 0, 0, 0 };
            int r = command("TEST UNIT READY", id, tur, 6, 0);
            if(r != CE_DEV_NO_RESPONSE) {
                printf("  FAIL: disabled ID answered\n");
                failures++;
            }
            break;
        }
    }

    printf("\n%s - %d failures\n", failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}
