//--------------------------------------------------
// 04xx - Dcreate, Ddelete, Frename, Fdelete - all in \FT\D
//--------------------------------------------------
#include <mint/osbind.h>

#include "fsutil.h"

static void recDcreate(WORD no, const char *title, const char *name)    // create, check it's there, delete
{
    rec_test(no, title);
    fs_cleanup(name);
    int32_t res = Dcreate(name);
    rec_x("ret", res);
    rec_x("exists", filenameExists((char *) name));
    if(res == 0) {
        rec_x("ddelete", Ddelete(name));
        rec_x("existsAfter", filenameExists((char *) name));
    }
}

static void recDcreateChar(WORD no, char c)
{
    char name[2] = {c, 0};
    char title[40];
    ce_snprintf(title, sizeof(title), "Dcreate single char '%c'", c);
    recDcreate(no, title, name);
}

void test04(void)
{
    int32_t res, f;

    out_s("Dcreate, Ddelete, Frename, Fdelete");
    fs_subdir("D");

    //------------ Dcreate
    recDcreate(0x0401, "Dcreate just filename",           "TESTDIR");
    recDcreate(0x0402, "Dcreate filename & extension",    "TEST.D");
    recDcreate(0x0403, "Dcreate full 8.3",                "TESTTEST.DIR");
    recDcreate(0x0404, "Dcreate only extension",          ".DIR");
    recDcreate(0x0406, "Dcreate lowercase",               "lower");
    recDcreate(0x0407, "Dcreate name > 8 chars",          "LONGDIRNAME");
    recDcreate(0x0408, "Dcreate ext > 3 chars",           "DIR.LONG");

    rec_test(0x0405, "Dcreate already existing dir");
    (void) Dcreate("TESTDIR");
    rec_x("ret", Dcreate("TESTDIR"));
    Ddelete("TESTDIR");

    rec_test(0x0409, "Dcreate over existing file");
    makeFile("AFILE", 1);
    rec_x("ret", Dcreate("AFILE"));
    Fdelete("AFILE");

    rec_test(0x040a, "Dcreate found name of long name");
    (void) Dcreate("LONGDIRNAME");
    {
        char dta[44] ALIGNED;
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        res = Fsfirst("LONG*", 0x10);
        rec_x("ret", res);
        if(res == 0) rec_xs("name", dta + DTA_NAME);
        rec_x("dsetpath", Dsetpath("LONGDIRN"));
        fs_base();
        Dsetpath("D");
    }
    fs_cleanup("LONGDIRN");
    fs_cleanup("LONGDIRNAME");

    // single valid chars - only a few, every folder costs a folder descriptor on TOS 1.0x native drives
    recDcreateChar(0x0410, 'A');
    recDcreateChar(0x0412, '0');
    recDcreateChar(0x0413, '!');
    recDcreateChar(0x0416, '%');
    recDcreateChar(0x0421, '-');
    recDcreateChar(0x0424, '_');
    recDcreateChar(0x0427, '~');

    rec_test(0x0431, "Dcreate invalid char '*'");     rec_x("ret", Dcreate("*"));
    rec_test(0x0432, "Dcreate invalid char '?'");     rec_x("ret", Dcreate("?"));
    rec_test(0x0433, "Dcreate '\\'");                 rec_x("ret", Dcreate("\\"));
    rec_test(0x0434, "Dcreate empty name");           rec_x("ret", Dcreate(""));
    rec_test(0x043a, "Dcreate '.'");                  rec_x("ret", Dcreate("."));
    rec_test(0x043b, "Dcreate '..'");                 rec_x("ret", Dcreate(".."));
    // not tested: Dcreate("A*B") - TOS 1.04 creates it and then can't delete it

    rec_test(0x0435, "Dcreate relative EXISTDIR\\NEWDIR");
    fs_base();
    res = Dcreate("D\\SUBDIR1");
    rec_x("ret", res);
    rec_x("dsetpath", Dsetpath("\\FT\\D\\SUBDIR1"));

    rec_test(0x0436, "Dcreate absolute \\EXISTDIR\\NEWDIR");
    rec_x("ret", Dcreate("\\FT\\D\\SUBDIR2"));
    rec_x("dsetpath", Dsetpath("\\FT\\D\\SUBDIR2"));

    rec_test(0x0437, "Dcreate NEWDIR\\NEWDIR");
    Dsetpath("\\FT\\D");
    rec_x("ret", Dcreate("SUBDIR3\\SUBDIR4"));
    rec_x("dsetpath", Dsetpath("\\FT\\D\\SUBDIR3"));

    rec_test(0x0438, "Dcreate trailing backslash NEWDIR\\");
    Dsetpath("\\FT\\D");
    rec_x("ret", Dcreate("SUBDIR5\\"));
    rec_x("dsetpath", Dsetpath("\\FT\\D\\SUBDIR5"));

    rec_test(0x0439, "Dcreate with drive letter");
    char tmp[80];
    ce_snprintf(tmp, sizeof(tmp), "%c:\\FT\\D\\SUBDIR6", 'A' + drive);
    Dsetpath("\\FT\\D");
    rec_x("ret", Dcreate(tmp));
    rec_x("dsetpath", Dsetpath("\\FT\\D\\SUBDIR6"));

    Dsetpath("\\FT\\D");
    Ddelete("SUBDIR1");
    Ddelete("SUBDIR2");
    Ddelete("SUBDIR5");
    Ddelete("SUBDIR6");

    //------------ Ddelete
    rec_test(0x0441, "Ddelete empty dir");
    (void) Dcreate("TOBEDELE");
    rec_x("ret", Ddelete("TOBEDELE"));
    rec_x("exists", filenameExists("TOBEDELE"));

    rec_test(0x0442, "Ddelete non-empty dir");
    (void) Dcreate("DELETEME");
    f = Fcreate("DELETEME\\SUBFILE", 0);
    if(f >= 0) Fclose((int16_t) f);
    rec_x("ret", Ddelete("DELETEME"));
    rec_x("exists", filenameExists("DELETEME"));

    rec_test(0x0443, "Ddelete non-existing dir");
    rec_x("ret", Ddelete("HOGOFOGO"));

    rec_test(0x0444, "Ddelete a file");
    rec_x("ret", Ddelete("DELETEME\\SUBFILE"));
    rec_x("exists", filenameExists("DELETEME\\SUBFILE"));

    rec_test(0x0445, "Ddelete dir with only a sub dir");
    Fdelete("DELETEME\\SUBFILE");
    (void) Dcreate("DELETEME\\SUB");
    rec_x("ret", Ddelete("DELETEME"));
    Ddelete("DELETEME\\SUB");
    rec_x("retEmpty", Ddelete("DELETEME"));

    rec_test(0x0446, "Ddelete the current dir");
    (void) Dcreate("CURDIR");
    Dsetpath("CURDIR");
    rec_x("ret", Ddelete("\\FT\\D\\CURDIR"));
    Dsetpath("\\FT\\D");
    rec_x("exists", filenameExists("CURDIR"));
    Ddelete("CURDIR");

    rec_test(0x0447, "Ddelete with trailing backslash");
    (void) Dcreate("TRAIL");
    rec_x("ret", Ddelete("TRAIL\\"));
    rec_x("exists", filenameExists("TRAIL"));
    Ddelete("TRAIL");

    rec_test(0x0448, "Ddelete '.' and '..'");
    (void) Dcreate("DOTS");
    Dsetpath("DOTS");
    rec_x("dot", Ddelete("."));
    rec_x("dotdot", Ddelete(".."));                     // must not delete the parent (\FT\D)
    fs_base();
    rec_x("parentExists", filenameExists("D"));
    (void) Dcreate("D");                                // if it was deleted, the tests below still need it
    Dsetpath("D");
    Ddelete("DOTS");

    //------------ Frename
    fs_cleanup("MYFILE");
    fs_cleanup("NEWFILE");

    rec_test(0x0451, "Frename existing file");
    makeFile("MYFILE", 100);
    rec_x("ret", Frename(0, "MYFILE", "NEWFILE"));
    rec_x("oldExists", filenameExists("MYFILE"));
    rec_x("newExists", filenameExists("NEWFILE"));
    rec_x("newSize", fileSize("NEWFILE"));

    rec_test(0x0452, "Frename non-existing file");
    rec_x("ret", Frename(0, "NOTEXIST", "NEWFILE2"));

    rec_test(0x0453, "Frename to invalid name DERP*");
    res = Frename(0, "NEWFILE", "DERP*");
    rec_x("ret", res);
    rec_x("oldExists", filenameExists("NEWFILE"));
    if(res == 0) (void) Frename(0, "DERP*", "NEWFILE");

    rec_test(0x0454, "Frename a directory");
    fs_cleanup("MYDIR");
    fs_cleanup("NEWDIR");
    (void) Dcreate("MYDIR");
    makeFile("MYDIR\\IN.TXT", 7);
    rec_x("ret", Frename(0, "MYDIR", "NEWDIR"));
    rec_x("oldExists", filenameExists("MYDIR"));
    rec_x("newExists", filenameExists("NEWDIR"));
    rec_x("contentSize", fileSize("NEWDIR\\IN.TXT"));

    rec_test(0x0455, "Frename to existing file name");
    makeFile("MYFILE", 10);
    rec_x("ret", Frename(0, "MYFILE", "NEWFILE"));
    rec_x("newSize", fileSize("NEWFILE"));
    rec_x("oldSize", fileSize("MYFILE"));

    rec_test(0x0456, "Frename move file to other dir");
    rec_x("ret", Frename(0, "MYFILE", "NEWDIR\\MOVED"));
    rec_x("oldExists", filenameExists("MYFILE"));
    rec_x("movedSize", fileSize("NEWDIR\\MOVED"));

    rec_test(0x0457, "Frename move file up with ..");
    Dsetpath("NEWDIR");
    rec_x("ret", Frename(0, "MOVED", "..\\MOVEDUP"));
    Dsetpath("\\FT\\D");
    rec_x("upSize", fileSize("MOVEDUP"));

    rec_test(0x0458, "Frename to other drive");
    if(otherDrive >= 0) {
        ce_snprintf(tmp, sizeof(tmp), "%c:\\FSXDRV.TMP", 'A' + otherDrive);
        res = Frename(0, "MOVEDUP", tmp);
        rec_x("ret", res);
        rec_x("srcExists", filenameExists("MOVEDUP"));
        if(res == 0) {                                  // went over? remove it there
            Fdelete(tmp);
        }
    }

    rec_test(0x0459, "Frename dir to existing dir name");
    (void) Dcreate("OTHERDIR");
    rec_x("ret", Frename(0, "NEWDIR", "OTHERDIR"));

    rec_test(0x045a, "Frename move dir into other dir");
    rec_x("ret", Frename(0, "NEWDIR", "OTHERDIR\\NEWDIR"));
    rec_x("srcExists", filenameExists("NEWDIR"));
    rec_x("dstContent", fileSize("OTHERDIR\\NEWDIR\\IN.TXT"));
    fs_cleanup("NEWDIR");
    fs_cleanup("OTHERDIR");

    rec_test(0x045b, "Frename lowercase + long names");
    makeFile("RENSRC", 3);
    rec_x("ret", Frename(0, "rensrc", "renamedlongname.text"));
    {
        char dta[44] ALIGNED;
        memset(dta, 0, 44);
        Fsetdta((_DTA *) dta);
        res = Fsfirst("RENAMED*.*", 0x00);
        rec_x("find", res);
        if(res == 0) rec_xs("name", dta + DTA_NAME);
        if(res == 0) Fdelete(dta + DTA_NAME);
    }

    rec_test(0x045c, "Frename open file");
    makeFile("OPENREN", 50);
    f = Fopen("OPENREN", 0);
    rec_x("open", f >= 0);
    rec_x("ret", Frename(0, "OPENREN", "OPENREN2"));
    if(f >= 0) {
        char b[8];
        rec_x("readAfter", Fread((int16_t) f, 8, b));
        rec_x("close", Fclose((int16_t) f));
    }
    fs_cleanup("OPENREN");
    fs_cleanup("OPENREN2");

    rec_test(0x045d, "Frename file to same name");
    makeFile("SAME", 4);
    rec_x("ret", Frename(0, "SAME", "SAME"));
    rec_x("exists", filenameExists("SAME"));
    fs_cleanup("SAME");

    //------------ Fdelete
    rec_test(0x0461, "Fdelete existing file");
    makeFile("MYFILE", 1);
    rec_x("ret", Fdelete("MYFILE"));
    rec_x("exists", filenameExists("MYFILE"));

    rec_test(0x0462, "Fdelete non-existing file");
    rec_x("ret", Fdelete("NOTEXIST"));

    rec_test(0x0463, "Fdelete a directory");
    (void) Dcreate("MYDIR");
    rec_x("ret", Fdelete("MYDIR"));
    rec_x("exists", filenameExists("MYDIR"));
    Ddelete("MYDIR");

    rec_test(0x0464, "Fdelete with wildcard");
    makeFile("WILD1", 1);
    makeFile("WILD2", 1);
    rec_x("ret", Fdelete("WILD*"));
    rec_x("wild1", filenameExists("WILD1"));
    rec_x("wild2", filenameExists("WILD2"));
    fs_cleanup("WILD1");
    fs_cleanup("WILD2");

    rec_test(0x0465, "Fdelete in non-existing dir");
    rec_x("ret", Fdelete("NODIR\\FILE"));

    rec_test(0x0466, "Fdelete with path");
    (void) Dcreate("SUBD");
    makeFile("SUBD\\F", 1);
    rec_x("ret", Fdelete("SUBD\\F"));
    rec_x("exists", filenameExists("SUBD\\F"));
    Ddelete("SUBD");

    rec_test(0x0467, "Fdelete lowercase name");
    makeFile("LOWDEL", 1);
    rec_x("ret", Fdelete("lowdel"));
    rec_x("exists", filenameExists("LOWDEL"));
    fs_cleanup("LOWDEL");

    fs_cleanup("NEWFILE");
    fs_cleanup("MOVEDUP");
    fs_base();
    fs_cleanup("D");
    fs_base();
}
