//--------------------------------------------------
// 0Bxx - limits: many folders, deep folders, many files in a folder - in \FT\M
//
// Runs last: on TOS 1.0x native drives GEMDOS keeps a folder descriptor for every folder it has seen in its 'OS pool'
// and runs out after ~40 folders (the 40 folder bug, FOLDRxxx.PRG adds more). Then folder calls fail or TOS crashes -
// the counts here show where that happens. On the CE drive TOS never sees the folders, so there's no such limit.
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

#define MANY_DIRS       60
#define DEEP_DIRS       24
#define MANY_FILES      300

void test0b(void)
{
    int i;
    int32_t res;
    char name[32];

    out_s("Limits: many folders, deep folders, many files");
    fs_subdir("M");

    rec_test(0x0b01, "60 folders: create, enter, leave");
    int created = 0, entered = 0;
    int32_t firstErr = 0;
    for(i=0; i<MANY_DIRS; i++) {
        ce_snprintf(name, sizeof(name), "DIR%02d", i);
        res = Dcreate(name);
        if(res != 0) {
            if(!firstErr) firstErr = res;
            break;
        }
        created++;
        if(Dsetpath(name) != 0) {
            break;
        }
        entered++;
        Dsetpath("..");
    }
    rec_x("created", created);
    rec_x("entered", entered);
    rec_x("firstErr", firstErr);
    rec_path("pathAfter");

    rec_test(0x0b02, "60 folders: Fsfirst lists them");
    rec_search("DIR*", 0x10, 0);

    rec_test(0x0b03, "60 folders: a file in each");
    int files = 0;
    for(i=0; i<created; i++) {
        ce_snprintf(name, sizeof(name), "DIR%02d\\F.TXT", i);
        if(makeFile(name, 1) != 0) {
            break;
        }
        files++;
    }
    rec_x("files", files);

    rec_test(0x0b04, "60 folders: delete all");
    int deleted = 0;
    for(i=0; i<created; i++) {
        ce_snprintf(name, sizeof(name), "DIR%02d\\F.TXT", i);
        Fdelete(name);
        ce_snprintf(name, sizeof(name), "DIR%02d", i);
        if(Ddelete(name) == 0) {
            deleted++;
        }
    }
    rec_x("deleted", deleted);
    rec_search("*.*", 0x10, 1);

    // native drive: 24 levels end in "OUT OF INTERNAL MEMORY" + SYSTEM HALTED (seen on TOS 1.04 and 2.06) - 8 there
    int deepDirs = (drive < 2) ? 8 : DEEP_DIRS;
    rec_test(0x0b10, "deep folders (24 levels, native: 8)");
    rec_f("levels", deepDirs);
    int depth = 0;
    firstErr = 0;
    for(i=0; i<deepDirs; i++) {
        ce_snprintf(name, sizeof(name), "LEVEL%02d", i);
        res = Dcreate(name);
        if(res != 0) {
            firstErr = res;
            break;
        }
        if(Dsetpath(name) != 0) {
            break;
        }
        depth++;
    }
    rec_x("depth", depth);
    rec_x("firstErr", firstErr);
    rec_path("path");
    res = makeFile("DEEP.TXT", 33);
    rec_x("fileDeep", res);
    rec_x("sizeDeep", fileSize("DEEP.TXT"));
    fs_base();
    Dsetpath("M");
    rec_x("deleteAll", filenameExists("LEVEL00"));
    deleteRecursive("LEVEL00");
    rec_x("gone", filenameExists("LEVEL00"));

    rec_test(0x0b20, "300 files in a folder");
    (void) Dcreate("FILES");
    Dsetpath("FILES");
    int made = 0;
    firstErr = 0;
    for(i=0; i<MANY_FILES; i++) {
        ce_snprintf(name, sizeof(name), "F%04d.TXT", i);
        res = Fcreate(name, 0);
        if(res < 0) {
            firstErr = res;
            break;
        }
        Fwrite((int16_t) res, 4, name);
        Fclose((int16_t) res);
        made++;
        if((i & 31) == 0) Cconout('.');
    }
    rec_x("made", made);
    rec_x("firstErr", firstErr);
    rec_search("*.*", 0x00, 0);

    rec_test(0x0b21, "300 files: Fsfirst exact names");
    int found = 0;
    for(i=0; i<made; i += 37) {
        char dta[44] ALIGNED;
        Fsetdta((_DTA *) dta);
        ce_snprintf(name, sizeof(name), "F%04d.TXT", i);
        if(Fsfirst(name, 0) == 0 && strcmp(dta + DTA_NAME, name) == 0) {
            found++;
        }
    }
    rec_x("found", found);

    rec_test(0x0b22, "300 files: delete while listing");
    {
        char dta[44] ALIGNED;
        int del = 0, rounds = 0;
        while(rounds < 20) {                        // delete what Fsfirst / Fsnext give, repeat until empty
            rounds++;
            memset(dta, 0, 44);
            Fsetdta((_DTA *) dta);
            res = Fsfirst("*.TXT", 0);
            if(res != 0) {
                break;
            }
            while(res == 0) {
                if(Fdelete(dta + DTA_NAME) == 0) {
                    del++;
                }
                res = Fsnext();
            }
        }
        rec_x("deleted", del);
        rec_f("rounds", rounds);
    }

    rec_test(0x0b30, "max open files (up to 100)");
    if(drive < 2) {
        // native drive: every open file takes OS pool memory - the pool runs out ("OUT OF INTERNAL MEMORY: USE
        // FOLDR100.PRG", SYSTEM HALTED - seen on TOS 1.04 and 2.06) before the handles do
        rec_comment("skipped - native TOS drive halts when the OS pool runs out");
    } else {
        static int16_t h[100];
        int n = 0;
        int32_t err = 0;
        makeFile("OPEN.TXT", 10);
        for(i=0; i<100; i++) {
            int32_t r = Fopen("OPEN.TXT", 0);
            if(r < 0) {
                err = r;
                break;
            }
            h[n++] = (int16_t) r;
        }
        rec_f("count", n);                          // TOS 2.06 native: 75, CE_DD: 40 (MAX_FILES)
        rec_x("atLeast40", n >= 40);
        rec_f("err", err);
        for(i=0; i<n; i++) {
            Fclose(h[i]);
        }
        int32_t r = Fopen("OPEN.TXT", 0);           // all handles back?
        rec_x("reopen", r >= 0);
        if(r >= 0) Fclose((int16_t) r);
    }

    fs_base();
    fs_cleanup("M");
    fs_base();
}
