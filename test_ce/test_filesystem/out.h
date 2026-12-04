#ifndef _OUT_H_
#define _OUT_H_

// test_filesystem output - everything goes through the recorder (common/rec.h), one value per line:
//
//   0301 # Fsfirst *.* attr 3f             - test header
//   0301 = ret 0                           - exact: must be the same on a native TOS drive and on the CE drive
//   0301 ~ count 77                        - fuzzy: may differ (handle numbers, free space, dates), never fails
//
// Run the test on a native TOS drive (floppy A:) and on the CE drive, compare the logs with fs_diff.py.

#include "../common/rec.h"

void byteToHex ( BYTE val, char *bfr);
void wordToHex ( WORD val, char *bfr);
void dwordToHex(DWORD val, char *bfr);

// old style results (test05, test06): header + "ok" (+ "ret") as exact values
void out_tr_b (WORD testNo, char *testName, BYTE result);
void out_tr_bw(WORD testNo, char *testName, BYTE result, WORD errorCode);
void out_tr_bd(WORD testNo, char *testName, BYTE result, DWORD errorCode);

void out_s   (char *str1);                  // comment line (## ...), not compared
void out_sc  (char *str1, char c);
void out_sw  (char *str1, WORD w1);

#endif
