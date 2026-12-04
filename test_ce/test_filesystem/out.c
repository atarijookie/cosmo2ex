#include <mint/osbind.h>

#include "../common/helpers.h"
#include "out.h"

void out_tr_b(WORD testNo, char *testName, BYTE result)
{
    rec_test(testNo, testName);
    rec_x("ok", result ? 1 : 0);
}

void out_tr_bw(WORD testNo, char *testName, BYTE result, WORD errorCode)
{
    rec_test(testNo, testName);
    rec_x("ok", result ? 1 : 0);
    rec_x("ret", (int16_t) errorCode);
}

void out_tr_bd(WORD testNo, char *testName, BYTE result, DWORD errorCode)
{
    rec_test(testNo, testName);
    rec_x("ok", result ? 1 : 0);
    rec_x("ret", (int32_t) errorCode);
}

void out_s(char *str1)
{
    if(str1[0]) {
        rec_comment(str1);
    }
}

void out_sc(char *str1, char c)
{
    char tmp[80];
    ce_snprintf(tmp, sizeof(tmp), "%s%c", str1, c);
    rec_comment(tmp);
}

void out_sw(char *str1, WORD w1)
{
    char tmp[80];
    ce_snprintf(tmp, sizeof(tmp), "%s%04x", str1, w1);
    rec_comment(tmp);
}

void byteToHex(BYTE val, char *bfr)
{
    static const char table[16] = {"0123456789ABCDEF"};

    bfr[0] = table[(val >> 4) & 0x0f];
    bfr[1] = table[val & 0x0f];
    bfr[2] = 0;
}

void wordToHex(WORD val, char *bfr)
{
    byteToHex(val >> 8, bfr + 0);
    byteToHex(val,      bfr + 2);
}

void dwordToHex(DWORD val, char *bfr)
{
    wordToHex(val >> 16, bfr + 0);
    wordToHex(val,       bfr + 4);
}
