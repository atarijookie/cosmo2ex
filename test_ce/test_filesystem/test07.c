//--------------------------------------------------
// 07xx - Fattrib, Fdatime, read-only files - in \FT\A
//
// TOS notes (tos.hyp): Fattrib on TOS 1.x - 3.x finds folders only when they have RO / hidden / system / archive set
// (else EFILNF); TOS 1.04 - 3.x accept only bits 0, 1, 2, 5 when setting (EACCDN otherwise), 1.00 / 1.02 write
// anything. Fdatime on older GEMDOS should be done as open - Fdatime - close.
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

#define T_TIME  ((12 << 11) | (34 << 5) | (56 / 2))         // 12:34:56
#define T_DATE  (((2001 - 1980) << 9) | (5 << 5) | 17)      // 2001-05-17
#define T_TIME2 ((1 << 11) | (2 << 5) | (4 / 2))            // 01:02:04
#define T_DATE2 (((1999 - 1980) << 9) | (12 << 5) | 31)     // 1999-12-31

static void recDatime(int16_t h, const char *keyRet, const char *keyTime, const char *keyDate, BYTE exact)
{
    WORD dt[2] = {0, 0};
    int32_t res = Fdatime((_DOSTIME *) dt, h, 0);
    rec_x(keyRet, res);
    if(exact) {
        rec_xh(keyTime, dt[0]);
        rec_xh(keyDate, dt[1]);
    } else {
        rec_f(keyTime, dt[0]);
        rec_f(keyDate, dt[1]);
    }
}

static void recDtaDate(const char *name)
{
    BYTE dta[44] ALIGNED;
    memset(dta, 0, 44);
    Fsetdta((_DTA *) dta);
    int32_t res = Fsfirst(name, 0x37);
    rec_x("dtaRet", res);
    rec_xh("dtaTime", (dta[DTA_TIME] << 8) | dta[DTA_TIME + 1]);
    rec_xh("dtaDate", (dta[DTA_DATE] << 8) | dta[DTA_DATE + 1]);
}

void test07(void)
{
    int32_t res, f;
    char buf[16];

    out_s("Fattrib, Fdatime");
    fs_subdir("A");

    //------------ Fattrib
    rec_test(0x0701, "Fattrib get - new file");
    makeFile("ATTR.TXT", 10);
    rec_x("ret", Fattrib("ATTR.TXT", 0, 0));

    rec_test(0x0702, "Fattrib set read only");
    rec_x("ret", Fattrib("ATTR.TXT", 1, 0x01));
    rec_x("get", Fattrib("ATTR.TXT", 0, 0));

    rec_test(0x0703, "Fopen read only file");
    f = Fopen("ATTR.TXT", 0);
    rec_x("mode0", f >= 0);
    if(f >= 0) Fclose((int16_t) f);
    f = Fopen("ATTR.TXT", 1);
    rec_x("mode1", f >= 0 ? 1 : f);
    if(f >= 0) {
        rec_x("write", Fwrite((int16_t) f, 3, "abc"));
        Fclose((int16_t) f);
    }
    f = Fopen("ATTR.TXT", 2);
    rec_x("mode2", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("size", fileSize("ATTR.TXT"));

    rec_test(0x0704, "Fcreate over read only file");
    f = Fcreate("ATTR.TXT", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("size", fileSize("ATTR.TXT"));

    rec_test(0x0705, "Fdelete read only file");
    rec_x("ret", Fdelete("ATTR.TXT"));
    rec_x("exists", filenameExists("ATTR.TXT"));

    rec_test(0x0706, "Frename read only file");
    res = Frename(0, "ATTR.TXT", "ATTR2.TXT");
    rec_x("ret", res);
    if(res == 0) (void) Frename(0, "ATTR2.TXT", "ATTR.TXT");

    rec_test(0x0707, "Fattrib clear, then delete");
    rec_x("ret", Fattrib("ATTR.TXT", 1, 0));
    rec_x("get", Fattrib("ATTR.TXT", 0, 0));
    rec_x("fdelete", Fdelete("ATTR.TXT"));

    rec_test(0x0708, "Fattrib get - folder");
    (void) Dcreate("ADIR");
    rec_x("ret", Fattrib("ADIR", 0, 0));

    rec_test(0x0709, "Fattrib set archive on folder");
    rec_x("ret", Fattrib("ADIR", 1, 0x30));
    rec_x("get", Fattrib("ADIR", 0, 0));
    rec_x("dsetpath", Dsetpath("ADIR"));
    Dsetpath("\\FT\\A");
    (void) Fattrib("ADIR", 1, 0x10);
    Ddelete("ADIR");

    rec_test(0x070a, "Fattrib non-existing file");
    rec_x("ret", Fattrib("NOFILE", 0, 0));

    rec_test(0x070b, "Fattrib in non-existing folder");
    rec_x("ret", Fattrib("NODIR\\NOFILE", 0, 0));

    rec_test(0x070c, "Fattrib hidden - Fsfirst attr 0 / 2");
    makeFile("HID.TXT", 4);
    rec_x("ret", Fattrib("HID.TXT", 1, 0x02));
    rec_x("get", Fattrib("HID.TXT", 0, 0));
    rec_x("found0", filenameExists("HID.TXT"));
    {
        char dta[44] ALIGNED;
        Fsetdta((_DTA *) dta);
        rec_x("first0", Fsfirst("HID.TXT", 0));
        rec_x("first2", Fsfirst("HID.TXT", 2));
    }
    f = Fopen("HID.TXT", 0);
    rec_x("fopen", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    (void) Fattrib("HID.TXT", 1, 0);
    Fdelete("HID.TXT");

    rec_test(0x070d, "Fattrib set dir bit on file");
    makeFile("DIRBIT", 4);
    rec_x("ret", Fattrib("DIRBIT", 1, 0x10));
    rec_x("get", Fattrib("DIRBIT", 0, 0));
    (void) Fattrib("DIRBIT", 1, 0);
    fs_cleanup("DIRBIT");

    rec_test(0x070e, "Fattrib set volume bit on file");
    makeFile("VOLBIT", 4);
    rec_x("ret", Fattrib("VOLBIT", 1, 0x08));
    rec_x("get", Fattrib("VOLBIT", 0, 0));
    (void) Fattrib("VOLBIT", 1, 0);
    fs_cleanup("VOLBIT");

    rec_test(0x070f, "Fcreate with read only attr");
    f = Fcreate("CRRO", 0x01);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) {
        rec_x("write", Fwrite((int16_t) f, 5, "hello"));
        rec_x("close", Fclose((int16_t) f));
    }
    rec_x("get", Fattrib("CRRO", 0, 0));
    rec_x("size", fileSize("CRRO"));
    fs_cleanup("CRRO");

    rec_test(0x0710, "Fcreate with hidden attr");
    f = Fcreate("CRHID", 0x02);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("get", Fattrib("CRHID", 0, 0));
    fs_cleanup("CRHID");

    //------------ Fdatime
    rec_test(0x0720, "Fdatime get - new file");
    makeFile("DT.TXT", 100);
    f = Fopen("DT.TXT", 0);
    if(f >= 0) {
        recDatime((int16_t) f, "ret", "time", "date", 0);
        Fclose((int16_t) f);
    }

    rec_test(0x0721, "Fdatime set (mode 2), reopen");
    f = Fopen("DT.TXT", 2);
    if(f >= 0) {
        WORD dt[2] = {T_TIME, T_DATE};
        rec_x("set", Fdatime((_DOSTIME *) dt, (int16_t) f, 1));
        recDatime((int16_t) f, "getOpen", "timeOpen", "dateOpen", 1);
        Fclose((int16_t) f);
    }
    f = Fopen("DT.TXT", 0);
    if(f >= 0) {
        recDatime((int16_t) f, "get", "time", "date", 1);
        Fclose((int16_t) f);
    }
    recDtaDate("DT.TXT");

    rec_test(0x0722, "Fdatime set on read only handle");
    f = Fopen("DT.TXT", 0);
    if(f >= 0) {
        WORD dt[2] = {T_TIME2, T_DATE2};
        rec_x("set", Fdatime((_DOSTIME *) dt, (int16_t) f, 1));
        Fclose((int16_t) f);
    }
    recDtaDate("DT.TXT");

    // TOS 1.04 - 3.06 don't change the file date on Fwrite (0723, 0727), TOS 4 does - CE copies both, intentional to
    // reproduce TOS behavior
    rec_test(0x0723, "Fdatime set, then Fwrite, close");
    f = Fopen("DT.TXT", 2);
    if(f >= 0) {
        WORD dt[2] = {T_TIME, T_DATE};
        rec_x("set", Fdatime((_DOSTIME *) dt, (int16_t) f, 1));
        rec_x("write", Fwrite((int16_t) f, 4, "data"));
        Fclose((int16_t) f);
    }
    {
        BYTE dta[44] ALIGNED;
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        rec_x("dtaRet", Fsfirst("DT.TXT", 0x37));
        WORD tm = (dta[DTA_TIME] << 8) | dta[DTA_TIME + 1];
        WORD dt = (dta[DTA_DATE] << 8) | dta[DTA_DATE + 1];
        rec_x("keptSetDate", tm == T_TIME && dt == T_DATE);
        rec_f("dtaTime", tm);
        rec_f("dtaDate", dt);
    }

    rec_test(0x0724, "Fdatime set, close without write");
    f = Fopen("DT.TXT", 1);
    if(f >= 0) {
        WORD dt[2] = {T_TIME2, T_DATE2};
        rec_x("set", Fdatime((_DOSTIME *) dt, (int16_t) f, 1));
        Fclose((int16_t) f);
    }
    recDtaDate("DT.TXT");

    rec_test(0x0725, "Fdatime on invalid handle");
    {
        WORD dt[2] = {0, 0};
        rec_x("get", Fdatime((_DOSTIME *) dt, 100, 0));
        rec_x("getClosed", Fdatime((_DOSTIME *) dt, (int16_t) f, 0));     // f is closed now
    }

    rec_test(0x0726, "Fdatime set invalid date");
    f = Fopen("DT.TXT", 2);
    if(f >= 0) {
        WORD dt[2] = {0xffff, 0xffff};
        rec_x("set", Fdatime((_DOSTIME *) dt, (int16_t) f, 1));
        Fclose((int16_t) f);
    }
    recDtaDate("DT.TXT");

    rec_test(0x0727, "File date changes on write");
    f = Fopen("DT.TXT", 2);                         // last set date was set by 0726 or 0724 - both in the past
    if(f >= 0) {
        WORD dt[2] = {T_TIME2, T_DATE2};
        Fdatime((_DOSTIME *) dt, (int16_t) f, 1);
        Fclose((int16_t) f);
    }
    f = Fopen("DT.TXT", 2);
    if(f >= 0) {
        Fseek(0, (int16_t) f, 2);
        rec_x("write", Fwrite((int16_t) f, 2, "zz"));
        Fclose((int16_t) f);
    }
    {
        BYTE dta[44] ALIGNED;
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        Fsfirst("DT.TXT", 0x37);
        WORD dt = (dta[DTA_DATE] << 8) | dta[DTA_DATE + 1];
        rec_x("dateChanged", dt != T_DATE2);
        rec_f("dtaDate", dt);
    }
    (void) buf;

    fs_cleanup("DT.TXT");
    fs_base();
    fs_cleanup("A");
    fs_base();
}
