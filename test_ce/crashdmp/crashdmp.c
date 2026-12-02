// CRASHDMP.TOS - shows the post-mortem info TOS stores on a crash (bombs) at $380, plus the STiK / CEPI cookies, so the
// crash address can be found in the program that crashed. Run it right after the crash (no reset in between).
#include <stdio.h>
#include <stdint.h>
#include <mint/osbind.h>

static uint32_t pm[0x6c / 4];           // $380 - $3EB
static uint8_t *romCopy;                // the ROM, saved to C:\\TOS.IMG - to disassemble TOS at the crash address
#define ROM_START   0x00fc0000
#define ROM_SIZE    (192UL * 1024)
static uint32_t jar[64];
static int jarCount;
static uint32_t stik[8];
static uint32_t stikBase[4];
static uint8_t  code[32];                // bytes around the crash PC - to find the place in a binary by searching
static uint32_t codeFrom;

static long readSuper(void)
{
    volatile uint32_t *p = (volatile uint32_t *) 0x380;
    int i;
    for(i = 0; i < 0x6c / 4 && i < (int) (sizeof(pm) / 4); i++) {
        pm[i] = p[i];
    }

    // the crash PC: in the address / bus error frame (2, 3 bombs) of the 68000 it's after status, address, IR, SR
    uint16_t *w = (uint16_t *) &pm[0x4c / 4];
    uint8_t exc = pm[0x44 / 4] >> 24;
    uint32_t pc = (exc == 2 || exc == 3) ? (((uint32_t) w[5] << 16) | w[6]) : (((uint32_t) w[1] << 16) | w[2]);
    codeFrom = (pc - 16) & ~1UL;
    if(codeFrom < 0x800 || (codeFrom > 0x00400000 && (codeFrom < 0x00fc0000 || codeFrom > 0x00feffe0))) {   // RAM or ROM only
        codeFrom = 0;
    } else {
        for(i = 0; i < 32; i++) code[i] = ((volatile uint8_t *) codeFrom)[i];
    }

    if(romCopy) {
        for(i = 0; i < (int) (ROM_SIZE / 4); i++) ((uint32_t *) romCopy)[i] = ((volatile uint32_t *) ROM_START)[i];
    }

    uint32_t *j = *(uint32_t **) 0x5a0;
    jarCount = 0;
    while(j && j[0] && jarCount < 31) {
        jar[2 * jarCount]     = j[0];
        jar[2 * jarCount + 1] = j[1];
        if(j[0] == 0x5354694bUL) {                  // 'STiK'
            uint32_t *s = (uint32_t *) j[1];
            for(i = 0; i < 8; i++) stik[i] = ((uint32_t *) ((uint8_t *) s + 10))[0 + i];   // after magic[10]
            uint32_t *bp = (uint32_t *) stik[3];    // sting_basepage
            if(bp) for(i = 0; i < 4; i++) stikBase[i] = bp[2 + i];      // p_tbase, p_tlen, p_dbase, p_dlen
        }
        j += 2;
        jarCount++;
    }
    return 0;
}

int main(void)
{
    int i;
    romCopy = (uint8_t *) Malloc(ROM_SIZE);
    Supexec(readSuper);

    uint16_t *w = (uint16_t *) &pm[0x4c / 4];       // $3CC: 16 words of the supervisor stack
    printf("\33ECRASHDMP  ($380 magic %08lX)\r\n", (unsigned long) pm[0]);
    unsigned exc = (unsigned) (pm[0x44 / 4] >> 24);
    printf("exception %u (2 bus err, 3 address err, 4 illegal instr.)\r\n", exc);
    for(i = 0; i < 8; i++) printf("D%d %08lX  A%d %08lX\r\n", i, (unsigned long) pm[1 + i], i, (unsigned long) pm[9 + i]);
    printf("USP %08lX\r\nSSP stack:", (unsigned long) pm[0x48 / 4]);
    for(i = 0; i < 16; i++) printf("%s%04X", (i % 8) ? " " : "\r\n ", w[i]);
    if(exc == 2 || exc == 3) {
        printf("\r\n68000 %s: access %04X%04X (%s), IR %04X, SR %04X, PC %04X%04X\r\n", exc == 3 ? "address error" : "bus error",
               w[1], w[2], (w[0] & 0x10) ? "read" : "write", w[3], w[4], w[5], w[6]);
    } else {
        printf("\r\n(68000: SR %04X PC %04X%04X)\r\n", w[0], w[1], w[2]);
    }
    if(codeFrom) {
        printf("code from %08lX:", (unsigned long) codeFrom);
        for(i = 0; i < 32; i++) printf("%s%02X", (i % 16) ? "" : "\r\n ", code[i]);
        printf("\r\n");
    }

    printf("\r\nSTiK: get_dftab %08lX ETM %08lX cfg %08lX bp %08lX\r\n", (unsigned long) stik[0],
           (unsigned long) stik[1], (unsigned long) stik[2], (unsigned long) stik[3]);
    printf("STiK text %08lX len %08lX data %08lX\r\n", (unsigned long) stikBase[0], (unsigned long) stikBase[1],
           (unsigned long) stikBase[2]);
    printf("cookies:");
    for(i = 0; i < jarCount; i++) {
        uint32_t k = jar[2 * i];
        printf("%s%c%c%c%c=%08lX", (i % 3) ? " " : "\r\n ", (int) (k >> 24), (int) ((k >> 16) & 0xff),
               (int) ((k >> 8) & 0xff), (int) (k & 0xff), (unsigned long) jar[2 * i + 1]);
    }
    if(romCopy) {
        long fh = Fcreate("C:\\TOS.IMG", 0);
        if(fh >= 0) {
            long w = Fwrite((int) fh, ROM_SIZE, romCopy);
            Fclose((int) fh);
            printf("\r\nROM saved to C:\\TOS.IMG (%ld B)", w);
        }
    }
    printf("\r\n\r\nPress a key.\r\n");
    Cnecin();
    return 0;
}
