// ce_cart_test - the cartridge device without the emulator: plays the Atari side of the protocol through ceCartRead()
// (ce_pico_cart/cart_protocol.h). Needs a running CE host.
//
//   build/ce_cart_test 2>log.txt
//
// Before the connection: signature, ECHO, BOOT_STATUS. Then waits for the host and runs the host's TEST_READ (60000 B -
// MORE parts) and TEST_WRITE (100000 B - NEED_DATA parts) of the translated drive, which check the data.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <vector>

#include "ce_cart.h"

#define ROM3            0x10000
#define BLOCK           0x4000
#define DATA            0x4200
#define DATA_MAX        (0x10000 - DATA)

#define CMD_ECHO        0x0001
#define CMD_BOOT_STATUS 0x0004
#define CMD_CE          0x0010
#define CMD_CE_CONTINUE 0x0011
#define CMD_CE_DATA     0x0012

#define ST_OK           0
#define ST_MORE         9
#define ST_NEED_DATA    10

#define TEST_READ       0x90
#define TEST_WRITE      0x91
#define HOSTMOD_TRANSLATED  3

static int failures = 0;
static uint32_t token = 0x10001;

static void check(bool ok, const char* what)
{
    printf("  %-50s %s\n", what, ok ? "OK" : "FAIL");
    if(!ok) {
        failures++;
    }
}

static uint16_t rd(uint32_t off) { return ceCartRead(off); }

static void sendWord(uint16_t w) { ceCartRead(ROM3 + w); }

static uint32_t sendFrame(uint16_t cmd, const std::vector<uint16_t>& payload)
{
    token += 0x10001;
    uint16_t sum = cmd + (token >> 16) + (token & 0xffff) + payload.size();

    sendWord(0xCA7E);
    sendWord(0x5EC7);
    sendWord(cmd);
    sendWord(token >> 16);
    sendWord(token & 0xffff);
    sendWord(payload.size());
    for(uint16_t w : payload) {
        sendWord(w);
        sum += w;
    }
    sendWord(sum);
    return token;
}

struct Reply { bool got; uint16_t status, length, scsi, dataOff; };

static Reply waitReply(uint32_t tok)
{
    Reply r = {};
    for(int i=0; i<100000; i++) {
        uint32_t t = ((uint32_t) rd(BLOCK) << 16) | rd(BLOCK + 2);
        if(t == tok) {
            r.got = true;
            r.status = rd(BLOCK + 4);
            r.length = rd(BLOCK + 6);
            r.scsi = rd(BLOCK + 14) & 0xff;
            r.dataOff = rd(BLOCK + 16);
            return r;
        }
        usleep(100);
    }
    return r;
}

static std::vector<uint16_t> ceHeader(uint8_t hostCmd, uint32_t bytes, uint16_t xorVal)
{
    uint8_t cdb[14] = {0x1f, 0xa0, 'C', 'E', HOSTMOD_TRANSLATED, hostCmd, (uint8_t) (bytes >> 16), (uint8_t) (bytes >> 8),
                       (uint8_t) bytes, (uint8_t) (xorVal >> 8), (uint8_t) xorVal, 0, 0, 0};
    std::vector<uint16_t> p;
    p.push_back(13);
    for(int i=0; i<14; i += 2) {
        p.push_back((cdb[i] << 8) | cdb[i + 1]);
    }
    return p;
}

static void testRead(uint32_t bytes, uint16_t xorVal)
{
    std::vector<uint8_t> got;
    Reply r = waitReply(sendFrame(CMD_CE, ceHeader(TEST_READ, bytes, xorVal)));
    int parts = 0;

    while(r.got && (r.status == ST_MORE || r.status == ST_OK)) {
        for(uint32_t i=0; i<r.length; i += 2) {
            uint16_t w = rd(DATA + r.dataOff + i);
            got.push_back(w >> 8);
            got.push_back(w & 0xff);
        }
        if(r.status == ST_OK) {
            break;
        }
        parts++;
        r = waitReply(sendFrame(CMD_CE_CONTINUE, {}));
    }

    bool dataOk = got.size() >= bytes;
    for(uint32_t i=0; dataOk && i<bytes; i += 2) {
        uint16_t w = (got[i] << 8) | got[i + 1];
        if(w != (uint16_t) ((i / 2) ^ xorVal)) {
            printf("    data wrong at %u: %04X\n", i, w);
            dataOk = false;
        }
    }

    char what[80];
    snprintf(what, sizeof(what), "TEST_READ %u B (%d MORE parts, status %d, scsi %02X)", bytes, parts, r.status, r.scsi);
    check(r.got && r.status == ST_OK && r.scsi == 0 && dataOk, what);
}

static void testWrite(uint32_t bytes, uint16_t xorVal)
{
    std::vector<uint16_t> data;
    for(uint32_t i=0; i<bytes / 2; i++) {
        data.push_back((uint16_t) (i ^ xorVal));
    }

    const uint32_t firstMax = (DATA_MAX - 16) / 2;      // words after the CE header
    std::vector<uint16_t> p = ceHeader(TEST_WRITE, bytes, xorVal);
    uint32_t sent = std::min<uint32_t>(firstMax, data.size());
    p.insert(p.end(), data.begin(), data.begin() + sent);

    Reply r = waitReply(sendFrame(CMD_CE, p));
    int parts = 0;

    while(r.got && r.status == ST_NEED_DATA) {
        parts++;
        uint32_t cnt = std::min<uint32_t>(std::min<uint32_t>(DATA_MAX / 2, data.size() - sent), (r.length + 1) / 2);
        std::vector<uint16_t> part(data.begin() + sent, data.begin() + sent + cnt);
        sent += cnt;
        r = waitReply(sendFrame(CMD_CE_DATA, part));
    }

    char what[80];
    snprintf(what, sizeof(what), "TEST_WRITE %u B (%d NEED_DATA parts, status %d, scsi %02X)", bytes, parts, r.status, r.scsi);
    check(r.got && r.status == ST_OK && r.scsi == 0, what);
}

int main(void)
{
    printf("start: %s\n", ceCartStart() ? "OK" : "FAILED");

    printf("before connection:\n");
    check(rd(BLOCK + 8) == 0x4345 && rd(BLOCK + 10) == 0x4341, "signature CECA");

    std::vector<uint16_t> echo;
    for(int i=0; i<40; i++) {
        echo.push_back(0x1234 + i * 0x0101);
    }
    Reply r = waitReply(sendFrame(CMD_ECHO, echo));
    bool same = r.got && r.length == echo.size() * 2;
    for(size_t i=0; same && i<echo.size(); i++) {
        same = rd(DATA + i * 2) == echo[i];
    }
    check(same, "ECHO 40 words");

    r = waitReply(sendFrame(CMD_BOOT_STATUS, {}));
    printf("    boot status %d\n", r.got ? rd(DATA) : -1);
    check(r.got && r.status == ST_OK, "BOOT_STATUS");

    printf("waiting for the CE host...\n");
    for(int i=0; i<300 && !ceCartIsConfigured(); i++) {
        usleep(100000);
    }
    check(ceCartIsConfigured(), "connected + config");
    sleep(1);

    r = waitReply(sendFrame(CMD_BOOT_STATUS, {}));
    check(r.got && rd(DATA) == 8, "BOOT_STATUS = connected");

    testRead(512, 0x1234);
    testRead(60000, 0xa55a);
    testWrite(512, 0x4321);
    testWrite(100000, 0x5aa5);

    printf("\n%s - %d failures\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
