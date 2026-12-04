//--------------------------------------------------
// 02xx - Dsetpath and Dgetpath
//
// Path values are recorded as Dgetpath() returns them - they all start with \FT, so they are the same on every drive.
// It seems that '.' in the middle of a Dsetpath() path can be ignored: TOS changes the current path step by step.
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

#define DEEP    "\\FT\\AMSTERDA.M\\DUSSELDO.RF\\COLOGNE\\BERLIN\\AMSTERDA.M\\BERLIN"

static void createTestDirs(void)
{
    char *testDirs[6] = {"AMSTERDA.M", "DUSSELDO.RF", "COLOGNE", "BERLIN", "AMSTERDA.M", "BERLIN"};
    int i;

    fs_base();
    fs_cleanup("AMSTERDA.M");
    for(i=0; i<6; i++) {
        (void) Dcreate(testDirs[i]);
        Dsetpath(testDirs[i]);
    }
    fs_base();

    int32_t f = Fcreate("AMSTERDA.M\\AFILE", 0);         // a file to Dsetpath() into
    if(f >= 0) Fclose((int16_t) f);
}

void test02(void)
{
    out_s("Dsetpath and Dgetpath");
    createTestDirs();

    //------------
    rec_test(0x0201, "Dsetpath relative, going deeper");
    rec_x("a", Dsetpath(FT_BASE));
    rec_x("b", Dsetpath("AMSTERDA.M"));
    rec_x("c", Dsetpath("DUSSELDO.RF"));
    rec_x("d", Dsetpath("COLOGNE"));
    rec_x("e", Dsetpath("BERLIN"));
    rec_x("f", Dsetpath("AMSTERDA.M"));
    rec_x("g", Dsetpath("BERLIN"));
    rec_path("path");

    rec_test(0x0203, "Dsetpath 3x .. then deeper");
    rec_x("a", Dsetpath(".."));
    rec_x("b", Dsetpath(".."));
    rec_x("c", Dsetpath(".."));
    rec_path("pathUp");
    rec_x("d", Dsetpath("BERLIN"));
    rec_x("e", Dsetpath("AMSTERDA.M"));
    rec_x("f", Dsetpath("BERLIN"));
    rec_path("path");

    rec_test(0x0204, "Dsetpath ..\\..\\.. then deeper in one");
    rec_x("a", Dsetpath("..\\..\\.."));
    rec_path("pathUp");
    rec_x("b", Dsetpath("BERLIN\\AMSTERDA.M\\BERLIN"));
    rec_path("path");

    rec_test(0x0205, "Dsetpath to drive root");
    rec_x("ret", Dsetpath("\\"));
    rec_path("path");

    rec_test(0x0206, "Dsetpath absolute and deep");
    rec_x("ret", Dsetpath(DEEP));
    rec_path("path");

    rec_test(0x0207, "Dsetpath to non-existing dir");
    rec_x("ret", Dsetpath("derp"));
    rec_path("pathAfter");

    rec_test(0x0208, "Dsetpath to current dir (.)");
    rec_x("ret", Dsetpath("."));
    rec_path("path");

    rec_test(0x0210, "Dsetpath .\\deeper from current");
    rec_x("a", Dsetpath("\\FT\\AMSTERDA.M\\DUSSELDO.RF\\COLOGNE"));
    rec_x("b", Dsetpath(".\\BERLIN\\AMSTERDA.M"));
    rec_path("path");

    rec_test(0x0211, "Dsetpath with . in the middle");
    rec_x("a", Dsetpath("\\FT\\AMSTERDA.M\\DUSSELDO.RF"));
    rec_x("b", Dsetpath("COLOGNE\\.\\BERLIN"));
    rec_path("path");

    rec_test(0x0212, "Dsetpath with . at the end");
    rec_x("a", Dsetpath("\\FT\\AMSTERDA.M\\DUSSELDO.RF"));
    rec_x("b", Dsetpath("COLOGNE\\BERLIN\\."));
    rec_path("path");

    rec_test(0x0213, "Dsetpath .\\..");
    rec_x("a", Dsetpath("\\FT\\AMSTERDA.M\\DUSSELDO.RF"));
    rec_x("b", Dsetpath(".\\.."));
    rec_path("path");

    //------------ new cases
    rec_test(0x0220, "Dsetpath lowercase");
    rec_x("ret", Dsetpath("\\ft\\amsterda.m\\dusseldo.rf"));
    rec_path("path");

    rec_test(0x0221, "Dsetpath with trailing backslash");
    rec_x("ret", Dsetpath("\\FT\\AMSTERDA.M\\"));
    rec_path("path");

    rec_test(0x0222, "Dsetpath to a file");
    fs_base();
    rec_x("ret", Dsetpath("AMSTERDA.M\\AFILE"));
    rec_path("pathAfter");

    rec_test(0x0223, "Dsetpath with drive letter (tested)");
    char tmp[80];
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\AMSTERDA.M", 'A' + drive);
    fs_base();
    rec_x("ret", Dsetpath(tmp));
    rec_path("path");

    rec_test(0x0224, "Dsetpath with other drive letter");
    if(otherDrive >= 0) {                       // sets the path of the other drive, the current one stays
        fs_base();
        ce_snprintf(tmp, sizeof(tmp), "%c:\\", 'A' + otherDrive);
        rec_x("ret", Dsetpath(tmp));
        rec_path("pathHere");
        rec_x("drvSame", Dgetdrv() == drive);
    }

    rec_test(0x0225, "Dsetpath .. from root");
    Dsetpath("\\");
    rec_x("ret", Dsetpath(".."));
    rec_path("path");

    rec_test(0x0226, "Dsetpath empty string");
    fs_base();
    rec_x("ret", Dsetpath(""));
    rec_path("path");

    rec_test(0x0227, "Dsetpath too many .. from 2 deep");
    Dsetpath("\\FT\\AMSTERDA.M");
    rec_x("ret", Dsetpath("..\\..\\..\\.."));
    rec_path("path");

    rec_test(0x0228, "Dsetpath name longer than 8.3");
    fs_base();
    rec_x("ret", Dsetpath("AMSTERDAMX.MXX"));       // TOS cuts it to AMSTERDA.MXX? or AMSTERDA.M?
    rec_path("path");

    rec_test(0x0229, "Dsetpath non-existing in the middle");
    fs_base();
    rec_x("ret", Dsetpath("AMSTERDA.M\\NOPE\\..\\DUSSELDO.RF"));
    rec_path("path");

    rec_test(0x0230, "Dgetpath right after Dsetdrv");
    Dsetpath(DEEP);
    Dsetdrv(drive);
    rec_path("path");
    char path[128];
    rec_x("retExplicit", Dgetpath(path, drive + 1));
    rec_xs("pathExplicit", path);

    fs_base();
    fs_cleanup("AMSTERDA.M");
    fs_base();
}
