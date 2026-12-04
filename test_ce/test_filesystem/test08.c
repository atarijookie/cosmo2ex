//--------------------------------------------------
// 08xx - file names: case, 8.3 cutting, odd chars, paths with . and .. - in \FT\N
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

// create a file by this name, record the result and the name(s) the folder shows then, delete it
static void recCreate(WORD no, const char *title, const char *name)
{
    rec_test(no, title);
    int32_t f = Fcreate(name, 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) {
        Fwrite((int16_t) f, 3, "xyz");
        Fclose((int16_t) f);
    }
    rec_search("*.*", 0x37, 1);                         // the only thing in the folder

    const char *p;
    for(p = name; *p && *p != ' '; p++);
    if(*p == ' ') {                                     // TOS 4 stores 'SP CE.TXT' with the space, but lists it as 'SP.TXT'
        (void) Fdelete(name);                           // - not deletable by that name, only by the one it was made with
    }

    char dta[44] ALIGNED;
    int round, deleted = 1;
    for(round=0; round<5 && deleted; round++) {         // empty the folder (skip . and ..)
        deleted = 0;
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        int32_t res = Fsfirst("*.*", 0x37);
        while(res == 0) {
            char *n = dta + DTA_NAME;
            if(strcmp(n, ".") != 0 && strcmp(n, "..") != 0) {
                if(dta[DTA_ATTR] & 0x10) {
                    deleteRecursive(n);
                } else {
                    if(dta[DTA_ATTR] & 0x07) (void) Fattrib(n, 1, 0);
                    Fdelete(n);
                }
                Fsetdta((_DTA *) dta);
                deleted = 1;
            }
            res = Fsnext();
        }
    }
}

void test08(void)
{
    int32_t f;

    out_s("File names");
    fs_subdir("N");

    recCreate(0x0801, "lowercase name",              "lower.txt");
    recCreate(0x0802, "name > 8 chars",              "LONGFILENAME.TXT");
    recCreate(0x0803, "extension > 3 chars",         "NAME.TEXT");
    recCreate(0x0804, "both too long",               "LONGFILENAME.TEXT");
    recCreate(0x0805, "two dots A.B.C",              "A.B.C");
    recCreate(0x0806, "space inside",                "SP CE.TXT");
    recCreate(0x0807, "starts with dot",             ".HIDDEN");
    recCreate(0x0808, "trailing dot",                "NAME.");
    recCreate(0x0809, "exact 8.3",                   "12345678.123");
    // TOS keeps any char in names - CE too: '+ , ; = [ ]' as they are, Atari chars as UTF-8 on the host
    recCreate(0x080a, "chars + , ; = [ ]",           "A+B,C;D");
    recCreate(0x080b, "chars [ ] =",                 "[A]=B");
    recCreate(0x080c, "high ASCII",                  "\x84\x94\x81.\x8e");
    // TOS 1.04 - 3.06 create 'STAR????.TXT' / 'QUES?.TXT' (TOS 4: EBADRQ) - CE does the same, intentional to reproduce
    // TOS behavior (old software might rely on it); on the host the '?' is stored as U+FF1F
    recCreate(0x080d, "wildcard * in name",          "STAR*.TXT");
    recCreate(0x080e, "wildcard ? in name",          "QUES?.TXT");
    recCreate(0x080f, "mixed case MiXeD.TxT",        "MiXeD.TxT");

    rec_test(0x0820, "open long name by cut name");
    makeFile("LONGFILENAME.TEXT", 9);
    f = Fopen("LONGFILE.TEX", 0);
    rec_x("cut", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    f = Fopen("LONGFILENAME.TEXT", 0);
    rec_x("long", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    f = Fopen("longfilename.text", 0);
    rec_x("longLower", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("fdeleteLong", Fdelete("LONGFILENAME.TEXT"));
    fs_cleanup("LONGFILE.TEX");

    rec_test(0x0821, "path with . and ..");
    (void) Dcreate("SUB");
    makeFile("SUB\\IN.TXT", 21);
    f = Fopen(".\\SUB\\..\\SUB\\.\\IN.TXT", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("size", fileSize("SUB\\..\\SUB\\IN.TXT"));

    rec_test(0x0822, "Fcreate in non-existing folder");
    f = Fcreate("NODIR\\FILE", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0823, "Fcreate with drive letter");
    char tmp[80];
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\N\\SUB\\DRV.TXT", 'A' + drive);
    f = Fcreate(tmp, 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("exists", filenameExists("SUB\\DRV.TXT"));

    rec_test(0x0824, "Fcreate name of existing folder");
    f = Fcreate("SUB", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0825, "Fopen a folder");
    f = Fopen("SUB", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0826, "Fopen with trailing backslash");
    f = Fopen("SUB\\IN.TXT\\", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0827, "Fopen empty name");
    f = Fopen("", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0828, "Fopen with wildcard");
    f = Fopen("SUB\\IN.*", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x0829, "Fopen on other path from root");
    f = Fopen("\\FT\\N\\SUB\\IN.TXT", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x082a, "Fopen from other current drive");
    if(otherDrive >= 0) {
        ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\N\\SUB\\IN.TXT", 'A' + drive);
        Dsetdrv(otherDrive);
        f = Fopen(tmp, 0);
        rec_x("ret", f >= 0 ? 1 : f);
        if(f >= 0) {
            char b[32];
            rec_x("read", Fread((int16_t) f, 32, b));
            Fclose((int16_t) f);
        }
        Dsetdrv(drive);
    }

    rec_test(0x0830, "Fsfirst from other current drive");
    if(otherDrive >= 0) {
        ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\N\\SUB\\*.*", 'A' + drive);
        Dsetdrv(otherDrive);
        rec_search(tmp, 0x37, 1);
        Dsetdrv(drive);
    }

    rec_test(0x082b, "relative path on other drive (X:name)");
    if(otherDrive >= 0) {
        ce_snprintf(tmp, sizeof(tmp), "%c:IN.TXT", 'A' + drive);   // X:IN.TXT = in X:'s current folder
        Dsetpath("\\FT\\N\\SUB");
        Dsetdrv(otherDrive);
        f = Fopen(tmp, 0);
        rec_x("ret", f >= 0 ? 1 : f);
        if(f >= 0) Fclose((int16_t) f);
        Dsetdrv(drive);
        fs_base();
        Dsetpath("N");
    }

    rec_test(0x082c, "lowercase drive letter");
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\N\\SUB\\IN.TXT", 'a' + drive);
    f = Fopen(tmp, 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x082d, "forward slash as separator");
    f = Fopen("SUB/IN.TXT", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x082e, "double backslash");
    f = Fopen("SUB\\\\IN.TXT", 0);
    rec_x("ret", f >= 0 ? 1 : f);
    if(f >= 0) Fclose((int16_t) f);

    rec_test(0x082f, "very long path (> 128 chars)");
    {
        char lp[220];
        strcpy(lp, "SUB");
        int i;
        for(i=0; i<20; i++) {                           // 3 + 20 * 7 + 7 = 150 chars
            strcat(lp, "\\..\\SUB");
        }
        strcat(lp, "\\IN.TXT");
        f = Fopen(lp, 0);
        rec_x("ret", f >= 0 ? 1 : f);
        if(f >= 0) Fclose((int16_t) f);
        rec_x("len", strlen(lp));
    }

    fs_base();
    fs_cleanup("N");
    fs_base();
}
