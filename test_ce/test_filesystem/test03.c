//--------------------------------------------------
// 03xx - Fsfirst, Fsnext, Fsetdta, Fgetdta
//
// \FT\S holds 23x FILE_xx (7 B), 23x FILENAME.Xxx (12 B), 4 folders DIR_0x, HIDDEN.HID (hidden), RDONLY.RO (read only),
// SYSTEM.SYS (system). Only 4 folders: TOS 1.0x runs out of folder descriptors (40 folder limit) on native drives.
// Each search records the count, folder count, CRC of the sorted names + attribs and (for short results) the names.
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

#define FILE_PAIRS  23
#define DIRS        4

static void createTestFiles(void)
{
    int i;
    int32_t f;
    char numString[8];
    char fileName[16];

    fs_subdir("S");

    for(i=0; i<FILE_PAIRS; i++) {
        byteToHex(i + 1, numString);

        strcpy(fileName, "FILE_");
        strcat(fileName, numString);
        f = Fcreate(fileName, 0);
        if(f >= 0) {
            Fwrite((int16_t) f, 7, fileName);
            Fclose((int16_t) f);
        }

        strcpy(fileName, "FILENAME.X");
        strcat(fileName, numString);
        f = Fcreate(fileName, 0);
        if(f >= 0) {
            Fwrite((int16_t) f, 12, fileName);
            Fclose((int16_t) f);
        }
    }

    for(i=0; i<DIRS; i++) {
        byteToHex(i + 1, numString);
        strcpy(fileName, "DIR_");
        strcat(fileName, numString);
        (void) Dcreate(fileName);
    }

    makeFile("HIDDEN.HID", 10);
    (void) Fattrib("HIDDEN.HID", 1, 0x02);
    makeFile("RDONLY.RO", 11);
    (void) Fattrib("RDONLY.RO", 1, 0x01);
    makeFile("SYSTEM.SYS", 12);
    (void) Fattrib("SYSTEM.SYS", 1, 0x04);

    makeFile("DIR_01\\INSIDE.TXT", 5);
}

static int countFoundItems(char *dta, char *fspec, WORD attribs, BYTE startNotCont, int stopAfter)
{
    int found = 0;

    if(startNotCont) {
        memset(dta, 0, 44);
    }

    Fsetdta((_DTA *) dta);

    if(startNotCont) {
        if(Fsfirst(fspec, attribs)) {
            return 0;
        }
        found++;
    }

    while(1) {
        if(found == stopAfter) {
            return found;
        }
        if(Fsnext()) {
            return found;
        }
        found++;
    }
}

#define NESTING_LEVEL   16

static void testNested(void)            // 16 searches in turn, each with its own DTA, fixed pseudo random order
{
    char dta[NESTING_LEVEL * 44] ALIGNED;
    int  cnt[NESTING_LEVEL], i, total;
    uint32_t rnd = 0x1234567;

    char d0[44] ALIGNED;
    total = countFoundItems(d0, "*.*", 0x37, TRUE, -1);

    memset(dta, 0, sizeof(dta));
    for(i=0; i<NESTING_LEVEL; i++) {
        cnt[i] = 0;
    }

    int rounds = 0;
    while(rounds < 2000) {
        rounds++;

        BYTE allDone = 1;
        for(i=0; i<NESTING_LEVEL; i++) {
            if(cnt[i] < total) {
                allDone = 0;
                break;
            }
        }
        if(allDone) {
            break;
        }

        do {
            rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
            i = rnd % NESTING_LEVEL;
        } while(cnt[i] >= total);

        int stopAfter = (rnd >> 8) % 8 + 1;
        int got = countFoundItems(dta + (i * 44), "*.*", 0x37, cnt[i] == 0, stopAfter);
        if(got == 0) {                  // search ended early - would loop forever
            cnt[i] = total + 1000;
        } else {
            cnt[i] += got;
        }
    }

    int sum = 0;
    for(i=0; i<NESTING_LEVEL; i++) {
        sum += cnt[i];
    }

    rec_x("total", total);
    rec_x("sumIsAll", sum == total * NESTING_LEVEL);
    rec_f("sum", sum);
}

static void testDtaCopy(void)           // Fsfirst in DTA 1, copy it to DTA 2 after 5 items, both go on
{
    char dta1[44] ALIGNED, dta2[44] ALIGNED, dta3[44] ALIGNED;
    int a = 0, b = 0, c;

    c = countFoundItems(dta3, "*.*", 0x37, TRUE, -1);

    a = countFoundItems(dta1, "*.*", 0x37, TRUE, 5);
    memcpy(dta2, dta1, 44);
    b = countFoundItems(dta2, "*.*", 0x37, FALSE, -1);      // continue in the copy
    a += countFoundItems(dta1, "*.*", 0x37, FALSE, -1);     // continue in the original

    rec_x("all", c);
    rec_x("copyGotRest", b == c - 5);
    rec_f("copy", b);
    rec_x("origGotAll", a == c);
    rec_f("orig", a);
}

void test03(void)
{
    out_s("Fsfirst, Fsnext, Fsetdta, Fgetdta");
    createTestFiles();

    char dta[44] ALIGNED;
    BYTE *bdta = (BYTE *) dta;
    int32_t res;

    rec_test(0x0301, "*.* attr 0x37 (all but label)");  rec_search("*.*", 0x37, 0);
    rec_test(0x0302, "*.* attr 0x10 (dirs)");           rec_search("*.*", 0x10, 0);
    rec_test(0x0303, "*.* attr 0x00");                  rec_search("*.*", 0x00, 0);
    rec_test(0x0304, "*.* attr 0x02 (hidden)");         rec_search("*.*", 0x02, 0);
    rec_test(0x0305, "*.* attr 0x04 (system)");         rec_search("*.*", 0x04, 0);
    rec_test(0x0306, "*.* attr 0x01 (read only)");      rec_search("*.*", 0x01, 0);
    rec_test(0x0307, "*.* attr 0x08 (label) in folder"); rec_search("*.*", 0x08, 1);
    rec_test(0x0308, "*.* attr 0x3f");                  rec_search("*.*", 0x3f, 0);
    rec_test(0x0309, "FILE_1*.*");                      rec_search("FILE_1*.*", 0x37, 1);
    rec_test(0x030a, "FILE_?5.*");                      rec_search("FILE_?5.*", 0x37, 1);
    rec_test(0x030b, "FILENAME.*2");                    rec_search("FILENAME.*2", 0x37, 0);
    rec_test(0x030c, "FILENAME.X0?");                   rec_search("FILENAME.X0?", 0x37, 0);
    rec_test(0x030d, "exact FILE_05 attr 0");           rec_search("FILE_05", 0x00, 1);
    rec_test(0x030e, "exact DIR_01 attr 0");            rec_search("DIR_01", 0x00, 1);
    rec_test(0x030f, "exact DIR_01 attr 0x10");         rec_search("DIR_01", 0x10, 1);
    rec_test(0x0310, "non-existing DOESNT.EXS");        rec_search("DOESNT.EXS", 0x00, 0);
    rec_test(0x0311, "* (no dot)");                     rec_search("*", 0x37, 0);
    rec_test(0x0312, "*. (no extension)");              rec_search("*.", 0x37, 0);
    rec_test(0x0313, "lowercase file_05");              rec_search("file_05", 0x00, 1);
    rec_test(0x0314, "lowercase *.x0?");                rec_search("*.x0?", 0x37, 0);
    rec_test(0x0315, "????????.???");                   rec_search("????????.???", 0x37, 0);
    rec_test(0x0316, "*.HID attr 0 (hidden not asked)"); rec_search("*.HID", 0x00, 1);
    rec_test(0x0317, "*.RO attr 0 (read only)");        rec_search("*.RO", 0x00, 1);
    rec_test(0x0318, "*.SYS attr 0 (system)");          rec_search("*.SYS", 0x00, 1);
    rec_test(0x0319, ".* attr 0x10 (. and ..)");        rec_search(".*", 0x10, 1);
    rec_test(0x031a, "DIR_01\\*.* attr 0x10 (sub)");    rec_search("DIR_01\\*.*", 0x10, 1);
    rec_test(0x031b, "FILE_0[1 (odd char)");            rec_search("FILE_0[1", 0x37, 0);

    char tmp[80];
    rec_test(0x0320, "from parent: S\\FILE_1*.*");
    fs_base();
    rec_search("S\\FILE_1*.*", 0x37, 1);

    rec_test(0x0321, "absolute with drive letter");
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\S\\FILENAME.X1?", 'A' + drive);
    rec_search(tmp, 0x37, 1);

    rec_test(0x0322, "absolute without drive letter");
    rec_search("\\FT\\S\\DIR_0?", 0x10, 1);

    rec_test(0x0323, "in non-existing folder");
    rec_search("NODIR\\*.*", 0x37, 0);

    rec_test(0x0324, "with .. in the path");
    rec_search("S\\DIR_01\\..\\FILE_0?", 0x37, 0);

    rec_test(0x0325, "*.* in an empty folder");
    fs_subdir("EMPTY");
    rec_search("*.*", 0x37, 1);
    rec_test(0x0326, "*.* attr 0 in an empty folder");
    rec_search("*.*", 0x00, 1);
    fs_base();
    Ddelete("EMPTY");

    Dsetpath("S");

    //------------
    rec_test(0x0330, "DTA contents of a file");
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    res = Fsfirst("FILENAME.X05", 0x37);
    rec_x("ret", res);
    rec_dta("", bdta, 0);
    rec_f("time", (bdta[DTA_TIME] << 8) | bdta[DTA_TIME + 1]);
    rec_f("date", (bdta[DTA_DATE] << 8) | bdta[DTA_DATE + 1]);
    rec_x("dateNonZero", ((bdta[DTA_DATE] << 8) | bdta[DTA_DATE + 1]) != 0);

    rec_test(0x0331, "DTA contents of a folder");
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    res = Fsfirst("DIR_02", 0x10);
    rec_x("ret", res);
    rec_dta("", bdta, 0);
    rec_x("dateNonZero", ((bdta[DTA_DATE] << 8) | bdta[DTA_DATE + 1]) != 0);

    rec_test(0x0332, "DTA name field is 0 padded");
    memset(dta, 'x', 44);
    Fsetdta((_DTA *) dta);
    res = Fsfirst("FILE_05", 0x00);
    rec_x("ret", res);
    rec_x("nameTerm", dta[DTA_NAME + 7] == 0);
    rec_f("after", (BYTE) dta[DTA_NAME + 8]);           // TOS leaves the rest as it was?

    rec_test(0x0333, "Fgetdta returns Fsetdta pointer");
    Fsetdta((_DTA *) dta);
    rec_x("same", (char *) Fgetdta() == dta);

    rec_test(0x0334, "Fsnext after ENMFIL");
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    res = Fsfirst("FILE_05", 0x00);
    rec_x("first", res);
    rec_x("next1", Fsnext());
    rec_x("next2", Fsnext());

    rec_test(0x0335, "Fsfirst again in the same DTA");
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    Fsfirst("*.*", 0x37);
    Fsnext();
    res = Fsfirst("FILENAME.X0?", 0x37);              // restart before the end of the first search
    int n = 0;
    while(res == 0 && n < 100) {
        n++;
        res = Fsnext();
    }
    rec_x("count", n);

    rec_test(0x0340, "16 nested searches");
    testNested();

    rec_test(0x0341, "DTA copied in the middle of search");
    testDtaCopy();

    rec_test(0x0342, "Fsnext continues after file ops");
    {
        int cnt = 0;
        char d3[44] ALIGNED;
        int all = countFoundItems(d3, "*.*", 0x37, TRUE, -1);
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        res = Fsfirst("*.*", 0x37);
        while(res == 0 && cnt < 200) {
            cnt++;
            if(cnt == 10) {                         // other GEMDOS calls between Fsnext calls
                char d2[44] ALIGNED;
                makeFile("ZZTMP.TMP", 3);
                Fsetdta((_DTA *) d2);
                Fsfirst("FILE_01", 0);
                Fsetdta((_DTA *) dta);
                Fdelete("ZZTMP.TMP");
            }
            res = Fsnext();
        }
        rec_f("count", cnt);                        // the new file may or may not show up
        rec_x("countOk", cnt == all || cnt == all + 1);
    }

    rec_test(0x0350, "volume label in root (attr 8)");
    Dsetpath("\\");
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    res = Fsfirst("*.*", 0x08);
    rec_f("ret", res);                              // native floppy / CE drive have different labels
    if(res == 0) {
        rec_fs("name", dta + DTA_NAME);
        rec_x("attrHasLabel", (bdta[DTA_ATTR] & 0x08) != 0);
    }

    fs_base();
    fs_cleanup("S");
    fs_base();
}
