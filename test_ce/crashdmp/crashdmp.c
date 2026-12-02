// CRASHDMP.TOS - shows the post-mortem info TOS stores on a crash (bombs) at $380, plus the STiK / CEPI cookies, so the
// crash address can be found in the program that crashed. Run it right after the crash (no reset in between).
#include <stdio.h>
#include <stdint.h>
#include <mint/osbind.h>

static uint32_t pm[0x6c / 4];           // $380 - $3EB
static uint32_t jar[64];
static int jarCount;
static uint32_t stik[8];
static uint32_t stikBase[4];
static uint32_t tpl;
static uint32_t tplFun[4];

static long readSuper(void)
{
    volatile uint32_t *p = (volatile uint32_t *) 0x380;
    int i;
    for(i = 0; i < 0x6c / 4 && i < (int) (sizeof(pm) / 4); i++) {
        pm[i] = p[i];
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
    Supexec(readSuper);

    uint16_t *w = (uint16_t *) &pm[0x4c / 4];       // $3CC: 16 words of the supervisor stack
    printf("\33ECRASHDMP  ($380 magic %08lX)\r\n", (unsigned long) pm[0]);
    printf("exception %u (4 bombs = 4: illegal instr.)\r\n", (unsigned) (pm[0x44 / 4] >> 24));
    for(i = 0; i < 8; i++) printf("D%d %08lX  A%d %08lX\r\n", i, (unsigned long) pm[1 + i], i, (unsigned long) pm[9 + i]);
    printf("USP %08lX\r\nSSP stack:", (unsigned long) pm[0x48 / 4]);
    for(i = 0; i < 16; i++) printf("%s%04X", (i % 8) ? " " : "\r\n ", w[i]);
    printf("\r\n(68000: SR %04X PC %04X%04X)\r\n", w[0], w[1], w[2]);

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
    printf("\r\n\r\nPress a key.\r\n");
    (void) tpl; (void) tplFun;
    Cnecin();
    return 0;
}
