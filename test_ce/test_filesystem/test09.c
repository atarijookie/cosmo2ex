//--------------------------------------------------
// 09xx - handles: more handles to one file, Fdup / Fforce (stdout to a file), handle limits - in \FT\H
// 0Axx - Pexec of a program from the tested drive
//--------------------------------------------------
#include <mint/osbind.h>
#include <mint/basepage.h>

#include "fsutil.h"

static void testHandles(void)
{
    int32_t f1, f2, res;
    char b[16];

    fs_subdir("H");

    //------------
    rec_test(0x0901, "2 handles: write by one, read by other");
    makeFile("TWO.TXT", 1000);                              // ABCD...
    f1 = Fopen("TWO.TXT", 2);
    f2 = Fopen("TWO.TXT", 0);
    rec_x("open", f1 >= 0 && f2 >= 0);
    if(f1 >= 0 && f2 >= 0) {
        memset(b, 0, sizeof(b));
        rec_x("read1", Fread((int16_t) f2, 4, b));          // fills the read buffer of handle 2 (CE_DD) / the cache
        rec_xs("data1", b);
        rec_x("seek", Fseek(0, (int16_t) f1, 0));
        rec_x("write", Fwrite((int16_t) f1, 8, "12345678"));
        memset(b, 0, sizeof(b));
        rec_x("read2", Fread((int16_t) f2, 4, b));          // bytes 4..7 - written meanwhile by handle 1
        rec_fs("data2", b);                                 // GEMDOS sees it at once, CE_DD's buffer may not
        Fseek(0, (int16_t) f2, 0);
        memset(b, 0, sizeof(b));
        rec_x("read3", Fread((int16_t) f2, 8, b));          // seek back: from the file
        rec_fs("data3", b);
    }
    if(f1 >= 0) Fclose((int16_t) f1);
    if(f2 >= 0) Fclose((int16_t) f2);
    {
        f2 = Fopen("TWO.TXT", 0);
        memset(b, 0, sizeof(b));
        if(f2 >= 0) {
            Fread((int16_t) f2, 8, b);
            Fclose((int16_t) f2);
        }
        rec_xs("afterClose", b);
    }

    rec_test(0x0902, "2 write handles, sizes after close");
    f1 = Fcreate("TWOW.TXT", 0);
    f2 = Fopen("TWOW.TXT", 1);
    rec_x("open", f1 >= 0 && f2 >= 0);
    if(f1 >= 0) Fwrite((int16_t) f1, 10, "0123456789");
    if(f2 >= 0) Fwrite((int16_t) f2, 3, "abc");
    if(f2 >= 0) Fclose((int16_t) f2);
    if(f1 >= 0) Fclose((int16_t) f1);
    rec_f("size", fileSize("TWOW.TXT"));                    // depends who closes last - TOS: f1's size
    {
        f1 = Fopen("TWOW.TXT", 0);
        memset(b, 0, sizeof(b));
        if(f1 >= 0) {
            Fread((int16_t) f1, 12, b);
            Fclose((int16_t) f1);
        }
        rec_fs("data", b);
    }

    rec_test(0x0903, "Fclose twice");
    f1 = Fopen("TWO.TXT", 0);
    rec_x("close1", Fclose((int16_t) f1));
    rec_x("close2", Fclose((int16_t) f1));

    rec_test(0x0904, "handle numbers >= 6");
    f1 = Fopen("TWO.TXT", 0);
    rec_x("ge6", f1 >= 6);
    rec_f("handle", f1);
    if(f1 >= 0) Fclose((int16_t) f1);

    rec_test(0x0905, "Fclose of a never opened handle");
    rec_x("h50", Fclose(50));
    rec_x("h-1", Fclose(-1));

    rec_test(0x0906, "Fread / Fwrite / Fseek handle 100");
    rec_x("read", Fread(100, 4, b));
    rec_x("write", Fwrite(100, 4, b));
    rec_x("seek", Fseek(0, 100, 0));

    // TOS doesn't check the open mode on Fwrite - CE copies it, intentional to reproduce TOS behavior
    rec_test(0x0907, "Fwrite on read only handle");
    f1 = Fopen("TWO.TXT", 0);
    rec_x("write", Fwrite((int16_t) f1, 4, "WXYZ"));
    Fclose((int16_t) f1);
    f1 = Fopen("TWO.TXT", 0);
    memset(b, 0, sizeof(b));
    Fread((int16_t) f1, 4, b);
    Fclose((int16_t) f1);
    rec_xs("data", b);

    rec_test(0x0908, "Fread on write only handle");
    f1 = Fopen("TWO.TXT", 1);
    memset(b, 0, sizeof(b));
    rec_x("read", Fread((int16_t) f1, 4, b));
    Fclose((int16_t) f1);

    rec_test(0x0909, "Fcreate truncates existing file");
    f1 = Fcreate("TWO.TXT", 0);
    rec_x("ret", f1 >= 0 ? 1 : f1);
    if(f1 >= 0) Fclose((int16_t) f1);
    rec_x("size", fileSize("TWO.TXT"));

    rec_test(0x090a, "Fcreate of an open file");
    f1 = Fopen("TWOW.TXT", 0);
    f2 = Fcreate("TWOW.TXT", 0);
    rec_x("ret", f2 >= 0 ? 1 : f2);
    if(f2 >= 0) {
        Fwrite((int16_t) f2, 2, "QQ");
        Fclose((int16_t) f2);
    }
    if(f1 >= 0) {
        memset(b, 0, sizeof(b));
        rec_f("readOld", Fread((int16_t) f1, 8, b));
        Fclose((int16_t) f1);
    }
    rec_x("size", fileSize("TWOW.TXT"));

    rec_test(0x090b, "Fdelete of an open file");
    f1 = Fopen("TWOW.TXT", 0);
    rec_x("ret", Fdelete("TWOW.TXT"));
    if(f1 >= 0) rec_x("close", Fclose((int16_t) f1));
    rec_x("exists", filenameExists("TWOW.TXT"));
    fs_cleanup("TWOW.TXT");

    //------------ Fforce: stdout to a file on the tested drive (shells do this for 'cmd > file')
    rec_test(0x0910, "Fforce stdout to file");
    f1 = Fcreate("STDOUT.TXT", 0);
    int32_t saved = Fdup(1);
    rec_x("dup", saved >= 0 ? 1 : saved);
    res = Fforce(1, (int16_t) f1);
    if(res == 0) {                                          // nothing to the screen (= the file) until stdout is back
        Fwrite(1, 6, "hello\n");                            // through GEMDOS handle 1
        Fforce(1, (int16_t) saved);
    }
    rec_x("force", res);
    if(saved >= 0) Fclose((int16_t) saved);
    Fclose((int16_t) f1);
    rec_x("size", fileSize("STDOUT.TXT"));
    f1 = Fopen("STDOUT.TXT", 0);
    if(f1 >= 0) {
        memset(b, 0, sizeof(b));
        Fread((int16_t) f1, sizeof(b) - 1, b);
        Fclose((int16_t) f1);
        rec_xs("data", b);
    }

    rec_test(0x0911, "Fforce stdin from file");
    makeFile("STDIN.TXT", 10);
    f1 = Fopen("STDIN.TXT", 0);
    saved = Fdup(0);
    res = Fforce(0, (int16_t) f1);
    rec_x("force", res);
    if(res == 0) {
        memset(b, 0, sizeof(b));
        rec_x("read", Fread(0, 4, b));
        rec_xs("data", b);
        Fforce(0, (int16_t) saved);
    }
    if(saved >= 0) Fclose((int16_t) saved);
    Fclose((int16_t) f1);

    rec_test(0x0912, "Fdup of a file handle");
    f1 = Fopen("STDIN.TXT", 0);
    res = Fdup((int16_t) f1);
    rec_f("ret", res);                                      // TOS: only standard handles - EIHNDL
    rec_x("retOk", res >= 0);
    if(res >= 0) Fclose((int16_t) res);
    Fclose((int16_t) f1);

    //------------ handle limit
    rec_test(0x0920, "open the same file 20 times");      // the limit itself: test0b (0b30)
    {
        int16_t h[20];
        int i, n = 0;
        for(i=0; i<20; i++) {
            int32_t r = Fopen("STDIN.TXT", 0);
            if(r < 0) {
                rec_x("err", r);
                break;
            }
            h[n++] = (int16_t) r;
        }
        rec_x("count", n);
        for(i=0; i<n; i++) {
            Fclose(h[i]);
        }
        int32_t r = Fopen("STDIN.TXT", 0);                  // all handles back?
        rec_x("reopen", r >= 0);
        if(r >= 0) Fclose((int16_t) r);
    }

    fs_base();
    fs_cleanup("H");
    fs_base();
}

//--------------------------------------------------
// child program for Pexec: 128 B of PC relative code, 130 B BSS. Its exit code depends on the 1st char of the
// command line: 'L' -> 100 + length, 'D' -> 200 + Dgetdrv(), 'F<name>' -> 300 if Fopen(name) worked else the error,
// 'P' -> 400 + strlen(Dgetpath()).
static const BYTE childCode[128] = {
    0x20, 0x6f, 0x00, 0x04, 0x43, 0xe8, 0x00, 0x80, 0x7e, 0x00, 0x1e, 0x19, 0x10, 0x11, 0x0c, 0x00,
    0x00, 0x44, 0x67, 0x12, 0x0c, 0x00, 0x00, 0x46, 0x67, 0x1c, 0x0c, 0x00, 0x00, 0x50, 0x67, 0x3a,
    0x06, 0x47, 0x00, 0x64, 0x60, 0x52, 0x3f, 0x3c, 0x00, 0x19, 0x4e, 0x41, 0x54, 0x8f, 0x3e, 0x00,
    0x06, 0x47, 0x00, 0xc8, 0x60, 0x42, 0x42, 0x67, 0x48, 0x69, 0x00, 0x01, 0x3f, 0x3c, 0x00, 0x3d,
    0x4e, 0x41, 0x50, 0x8f, 0x3e, 0x00, 0x4a, 0x80, 0x6b, 0x2e, 0x3f, 0x00, 0x3f, 0x3c, 0x00, 0x3e,
    0x4e, 0x41, 0x58, 0x8f, 0x3e, 0x3c, 0x01, 0x2c, 0x60, 0x1e, 0x45, 0xfa, 0x00, 0x24, 0x42, 0x67,
    0x2f, 0x0a, 0x3f, 0x3c, 0x00, 0x47, 0x4e, 0x41, 0x50, 0x8f, 0x7e, 0x00, 0x4a, 0x1a, 0x67, 0x04,
    0x52, 0x47, 0x60, 0xf8, 0x06, 0x47, 0x01, 0x90, 0x3f, 0x07, 0x3f, 0x3c, 0x00, 0x4c, 0x4e, 0x41
};

static int32_t writeChild(const char *name)
{
    BYTE hdr[28];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 0x60; hdr[1] = 0x1a;
    hdr[5] = sizeof(childCode);                     // text length (long at 2)
    hdr[13] = 130;                                  // BSS length (long at 10)

    int32_t f = Fcreate(name, 0);
    if(f < 0) {
        return f;
    }
    DWORD noReloc = 0;
    int32_t w = Fwrite((int16_t) f, 28, hdr);
    w += Fwrite((int16_t) f, sizeof(childCode), childCode);
    w += Fwrite((int16_t) f, 4, &noReloc);
    Fclose((int16_t) f);
    return (w == 28 + sizeof(childCode) + 4) ? 0 : -1;
}

static int32_t runChild(const char *prg, const char *args)
{
    char cmd[128];
    int len = strlen(args);
    cmd[0] = len;
    strcpy(cmd + 1, args);
    return Pexec(0, prg, cmd, 0);
}

static void testPexec(void)
{
    char tmp[80];
    int32_t res;

    fs_subdir("P");

    rec_test(0x0a01, "write child program");
    rec_x("ret", writeChild("CHILD.TOS"));
    makeFile("DATA.TXT", 5);

    rec_test(0x0a02, "Pexec 0 - cmdline length");
    rec_x("ret", runChild("CHILD.TOS", "Lhello"));

    rec_test(0x0a03, "Pexec 0 - child Dgetdrv");
    res = runChild("CHILD.TOS", "D");
    rec_x("isTested", res == 200 + drive);
    rec_f("ret", res);

    rec_test(0x0a04, "Pexec 0 - child Fopen relative");
    rec_x("ret", runChild("CHILD.TOS", "FDATA.TXT"));

    rec_test(0x0a05, "Pexec 0 - child Dgetpath");
    rec_x("ret", runChild("CHILD.TOS", "P"));

    rec_test(0x0a06, "Pexec 0 - absolute with drive");
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\P\\CHILD.TOS", 'A' + drive);
    rec_x("ret", runChild(tmp, "Lab"));

    rec_test(0x0a07, "Pexec 0 - from other current drive");
    if(otherDrive >= 0) {
        Dsetdrv(otherDrive);
        res = runChild(tmp, "D");
        rec_x("isOther", res == 200 + otherDrive);
        rec_f("ret", res);
        Dsetdrv(drive);
    }

    rec_test(0x0a08, "Pexec 0 - non-existing file");
    rec_x("ret", runChild("NOCHILD.TOS", "L"));

    rec_test(0x0a09, "Pexec 0 - not a program");
    rec_x("ret", runChild("DATA.TXT", "L"));

    rec_test(0x0a0a, "Pexec 0 - lowercase name");
    rec_x("ret", runChild("child.tos", "Lxyz"));

    rec_test(0x0a0b, "Pexec 3 - load, don't go");
    {
        char cmd[4] = {0, 0, 0, 0};
        BASEPAGE *bp = (BASEPAGE *) Pexec(3, "CHILD.TOS", cmd, 0);
        rec_x("ok", ((int32_t) bp) > 0);
        if(((int32_t) bp) > 0) {
            rec_x("tlen", bp->p_tlen);
            rec_x("blen", bp->p_blen);
            rec_x("code", memcmp((BYTE *) bp->p_tbase, childCode, sizeof(childCode)) == 0);
            Mfree(bp->p_env);
            Mfree(bp);
        } else {
            rec_x("ret", (int32_t) bp);
        }
    }

    rec_test(0x0a0c, "Pexec 0 - 20x in a row");
    {
        int i, good = 0;
        for(i=0; i<20; i++) {
            if(runChild("CHILD.TOS", "L1234") == 105) {
                good++;
            }
        }
        rec_x("good", good);
    }

    rec_test(0x0a0d, "open files survive Pexec");
    {
        int32_t f = Fopen("DATA.TXT", 0);
        char b[8];
        memset(b, 0, sizeof(b));
        Fread((int16_t) f, 2, b);
        rec_x("child", runChild("CHILD.TOS", "FDATA.TXT"));
        rec_x("read", Fread((int16_t) f, 3, b + 2));
        rec_xs("data", b);
        Fclose((int16_t) f);
    }

    fs_base();
    fs_cleanup("P");
    fs_base();
}

void test09(void)
{
    out_s("Handles, Fforce, Fdup");
    testHandles();
}

void test0a(void)
{
    out_s("Pexec");
    testPexec();
}
