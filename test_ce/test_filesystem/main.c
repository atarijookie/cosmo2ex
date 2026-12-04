//--------------------------------------------------
// test_filesystem - GEMDOS filesystem functions, as CE_DD has to provide them
//
// The test records what each call returns (common/rec.h) into FS<tos>_<drive>.LOG. Run it once on a native TOS drive
// (e.g. floppy A:) and once on the CE drive under the same TOS, then compare: fs_diff.py FS104_A.LOG FS104_C.LOG
// Everything happens in \FT of the tested drive, which is deleted before and after.
//
// Autorun (no keys): CE_TESTS.INF in the root of the start drive, line 'fs <drive> <groups>' - see ../main.c.
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

int  drive;
int  otherDrive;
WORD tosVersion;
static WORD fromDrive;

extern const char *autoRunArgs;         // ../main.c: "<drive> <groups>" when started from CE_TESTS.INF, else 0

void test01(void);
void test02(void);
void test03(void);
void test04(void);
void test05(WORD whichTests);
void test06(void);
void test07(void);
void test08(void);
void test09(void);
void test0a(void);
void test0b(void);

static void showMenu(void);
static void selectDrive(void);

#define G_01    0x0001
#define G_02    0x0002
#define G_03    0x0004
#define G_04    0x0008
#define G_05    0x0010
#define G_06    0x0020
#define G_07    0x0040
#define G_08    0x0080
#define G_09    0x0100
#define G_0A    0x0200
#define G_0B    0x0400
#define G_ALL   0x07ff

static int32_t machineTypeInSuper(void)
{
    return getMachineType();
}

static void pickOtherDrive(void)
{
    WORD drives = Drvmap();
    int i;

    otherDrive = -1;
    if(drive >= 2) {                                    // tested is a hard drive - prefer floppy A:
        if(drives & 1) {
            otherDrive = 0;
            return;
        }
    }
    for(i=2; i<16; i++) {
        if(i != drive && (drives & (1 << i))) {
            otherDrive = i;
            return;
        }
    }
}

// key / group letter -> group bits (+ test05 sub tests)
static WORD keyToGroups(char req, WORD *which05)
{
    if(req >= 'a' && req <= 'z') req -= 32;

    *which05 = 0xffff;
    switch(req) {
        case 'A': return G_ALL;
        case '1': return G_01;
        case '2': return G_02;
        case '3': return G_03;
        case '4': return G_04;
        case '5': return G_05;
        case '6': return G_06;
        case '7': return G_07;
        case '8': return G_08;
        case '9': return G_09;
        case 'P': return G_0A;
        case 'L': return G_0B;
        case 'O': *which05 = 0x01; return G_05;        // Fopen, Fcreate, Fclose
        case 'R': *which05 = 0x02; return G_05;        // Fread
        case 'S': *which05 = 0x04; return G_05;        // Fseek + READ
        case 'X': *which05 = 0x08; return G_05;        // Fread 10 files
        case 'W': *which05 = 0x10; return G_05;        // Fwrite
        case 'V': *which05 = 0x20; return G_05;        // Fwrite various
        case 'T': *which05 = 0x40; return G_05;        // Fseek + WRITE
    }
    return 0;
}

static void runGroups(WORD groups, WORD which05, int logDrive)
{
    char path[32], tmp[80];

    ce_snprintf(path, sizeof(path), "%c:\\FS%03x_%c.LOG", 'A' + logDrive, tosVersion & 0xfff, 'A' + drive);
    if(!rec_open(path)) {
        return;
    }

    rec_comment("CosmosEx filesystem test log, format: <test> <#|=|~> <key> <value>");
    ce_snprintf(tmp, sizeof(tmp), "tos %x machine %d", tosVersion, (int) Supexec(machineTypeInSuper));
    rec_comment(tmp);
    ce_snprintf(tmp, sizeof(tmp), "drive %c other %c groups %x", 'A' + drive, otherDrive >= 0 ? 'A' + otherDrive : '-', groups);
    rec_comment(tmp);
    ce_snprintf(tmp, sizeof(tmp), "drvmap %x", Drvmap());
    rec_comment(tmp);

    // the test folder, fresh
    Dsetdrv(drive);
    Dsetpath("\\");
    fs_cleanup("\\FT");
    rec_test(0x0001, "create test folder \\FT");
    rec_x("dcreate", Dcreate(FT_BASE));
    rec_x("dsetpath", Dsetpath(FT_BASE));

    if(groups & G_01) test01();
    if(groups & G_02) test02();
    if(groups & G_03) test03();
    if(groups & G_04) test04();
    if(groups & G_07) test07();
    if(groups & G_08) test08();
    if(groups & G_09) test09();
    if(groups & G_05) test05(which05);
    if(groups & G_06) test06();
    if(groups & G_0A) test0a();
    if(groups & G_0B) test0b();             // last - may hit the folder limit of TOS 1.0x

    Dsetdrv(drive);
    Dsetpath("\\");
    fs_cleanup("\\FT");
    rec_test(0x0002, "delete test folder \\FT");
    rec_x("gone", !filenameExists("\\FT"));

    rec_comment("end");
    rec_done();
}

int test_filesystem_main(void)
{
    removeAllWaitingKeys();

    fromDrive  = Dgetdrv();
    tosVersion = getTOSversion();

    //------------ autorun: "<drive> <groups>"
    if(autoRunArgs) {
        const char *a = autoRunArgs;
        while(*a == ' ') a++;
        char d = *a;
        if(d >= 'a' && d <= 'z') d -= 32;
        if(d < 'A' || d > 'P' || !(Drvmap() & (1 << (d - 'A')))) {
            ce_printf("fs autorun: bad drive '%c'\n", d);
            return 0;
        }
        drive = d - 'A';
        a++;
        while(*a == ' ') a++;

        WORD groups = 0, which05 = 0xffff, w;
        for(; *a && *a != ' ' && *a != '\r' && *a != '\n'; a++) {
            groups |= keyToGroups(*a, &w);
            if(w != 0xffff) which05 = w;
        }
        if(!groups) groups = G_ALL;

        pickOtherDrive();
        ce_printf("\33pFilesystem test - TOS %x, drive %c:\33q\n", tosVersion, 'A' + drive);
        runGroups(groups, which05, fromDrive);
        return 0;
    }

    //------------ interactive
    ce_printf("\33E\33pFilesystem Test - by Jookie, 2015-2026\33q\n");
    ce_printf("TOS version     : %x\n", tosVersion);
    ce_printf("Running from drv: %c\n", 'A' + fromDrive);

    selectDrive();
    pickOtherDrive();
    ce_printf("Tested drive    : %c, other drive: %c\n", 'A' + drive, otherDrive >= 0 ? 'A' + otherDrive : '-');

    WORD groups = 0, which05 = 0xffff;
    while(!groups) {
        showMenu();
        char req = Cnecin();
        if(req == 'q' || req == 'Q') {
            return 0;
        }
        groups = keyToGroups(req, &which05);
    }

    ce_printf("\33E");
    runGroups(groups, which05, fromDrive);

    ce_printf("Done. Press any key.\n");
    Cnecin();
    return 0;
}

static void showMenu(void)
{
    (void) Cconws("\33E");
    (void) Cconws("Select which tests to run (all in X:\\FT):\r\n");
    (void) Cconws(" \33p[ 1 ]\33q Dsetdrv, Dgetdrv, Dfree\r\n");
    (void) Cconws(" \33p[ 2 ]\33q Dsetpath and Dgetpath\r\n");
    (void) Cconws(" \33p[ 3 ]\33q Fsfirst, Fsnext, Fsetdta, Fgetdta\r\n");
    (void) Cconws(" \33p[ 4 ]\33q Dcreate, Ddelete, Frename, Fdelete\r\n");
    (void) Cconws(" \33p[ 5 ]\33q Fcreate, Fopen, Fclose, Fread, Fseek, Fwrite\r\n");
    (void) Cconws("       \33p[ O ]\33q Fopen, Fcreate, Fclose  \33p[ R ]\33q Fread\r\n");
    (void) Cconws("       \33p[ S ]\33q Fseek + READ  \33p[ X ]\33q Fread 10 files\r\n");
    (void) Cconws("       \33p[ W ]\33q Fwrite  \33p[ V ]\33q Fwrite various  \33p[ T ]\33q Fseek + WRITE\r\n");
    (void) Cconws(" \33p[ 6 ]\33q Fread, Fseek, Fwrite - buffer edges, random\r\n");
    (void) Cconws(" \33p[ 7 ]\33q Fattrib, Fdatime\r\n");
    (void) Cconws(" \33p[ 8 ]\33q file names, paths\r\n");
    (void) Cconws(" \33p[ 9 ]\33q handles, Fforce, Fdup\r\n");
    (void) Cconws(" \33p[ P ]\33q Pexec\r\n");
    (void) Cconws(" \33p[ L ]\33q limits: many / deep folders, many files\r\n");
    (void) Cconws(" \33p[ A ]\33q ALL TESTS\r\n");
    (void) Cconws(" \33p[ Q ]\33q QUIT\r\n");
}

static void selectDrive(void)
{
    WORD drives = Drvmap();
    int i;

    (void) Cconws("Drives available: ");
    for(i=0; i<16; i++) {
        if(drives & (1 << i)) {
            Cconout('A' + i);
        }
    }
    (void) Cconws("\r\nSelect drive    : ");

    char drv;
    while(1) {
        drv = Cnecin();
        if(drv >= 'A' && drv <= 'Z') {
            drv = drv - 'A';
        } else if(drv >= 'a' && drv <= 'z') {
            drv = drv - 'a';
        } else {
            continue;
        }

        if(drv <= 15 && (drives & (1 << drv))) {
            break;
        }
    }

    drive = drv;
    Cconout('A' + drv);
    (void) Cconws("\r\n");
}
