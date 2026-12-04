// vim: shiftwidth=4 softtabstop=4 tabstop=4 expandtab
// Tests of GEMDOS calls of the translated disk - here the file attributes (read only, hidden, dir) on a non-FAT drive

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <utime.h>
#include <algorithm>
#include <string>
#include <vector>

#include "doctest.h"

#include "misc/global.h"
#include "misc/settings.h"
#include "misc/utils.h"
#include "hdd/acsidatatrans.h"
#include "hdd/translated/translateddisk.h"
#include "hdd/translated/gemdos.h"
#include "hdd/translated/gemdos_errno.h"
#include "hdd/media/hosttools.h"

extern std::map<std::string, std::string> dotEnv;

// instead of the device: gives the handler the data the ST would send, keeps the status it returns
class FakeDataTrans : public AcsiDataTrans
{
public:
    std::vector<uint8_t> fromSt;
    uint8_t lastStatus = 0xff;

    bool recvData(uint8_t *data, uint32_t cnt) {
        memset(data, 0, cnt);
        memcpy(data, fromSt.data(), fromSt.size() < cnt ? fromSt.size() : cnt);
        return true;
    }

    void setStatus(uint8_t stat) {
        lastStatus = stat;
        AcsiDataTrans::setStatus(stat);
    }

    uint8_t sentByte(uint32_t i) { return i < count ? buffer[i] : 0xff; }      // the data the handler sends to the ST
};

// translated drive D: on a temp dir
struct TranslatedDiskHarness {
    std::string     settingsDir, drive;
    FakeDataTrans   dt;
    THwConfig       hwConfig;
    TranslatedDisk *td;

    TranslatedDiskHarness() {
        // the drive in /tmp, or in $CE_TEST_TMPDIR - to run the tests on another filesystem (e.g. a case-insensitive
        // one, like APFS on macOS)
        const char* tmpDir = getenv("CE_TEST_TMPDIR");
        std::string tmplDrive = std::string((tmpDir && tmpDir[0]) ? tmpDir : "/tmp") + "/ce_test_tdd_XXXXXX";

        char tmplS[] = "/tmp/ce_test_tds_XXXXXX";
        std::vector<char> tmplD(tmplDrive.begin(), tmplDrive.end());
        tmplD.push_back('\0');
        REQUIRE(mkdtemp(tmplS) != NULL);
        REQUIRE(mkdtemp(tmplD.data()) != NULL);
        settingsDir = tmplS;
        drive = tmplD.data();
        dotEnv["SETTINGS_DIR"] = settingsDir;

        uint8_t mac[6] = {0};
        Settings s(mac);
        s.setString("PATH_GEM_D", drive.c_str());

        memset(&hwConfig, 0, sizeof(hwConfig));
        td = new TranslatedDisk(&dt, &hwConfig);
    }

    ~TranslatedDiskHarness() {
        delete td;
        std::string cmd = "chmod -R u+w '" + drive + "'; rm -rf '" + drive + "' '" + settingsDir + "'";
        system(cmd.c_str());
    }

    std::string host(const std::string& name) { return drive + "/" + name; }

    void touch(const std::string& name, mode_t mode = 0644) {
        FILE *f = fopen(host(name).c_str(), "w");
        REQUIRE(f != NULL);
        fclose(f);
        REQUIRE(chmod(host(name).c_str(), mode) == 0);
    }

    mode_t modeOf(const std::string& name) {
        struct stat st;
        REQUIRE(stat(host(name).c_str(), &st) == 0);
        return st.st_mode & 07777;
    }

    // run GEMDOS function, which gets from ST: prefix bytes + Atari path, returns status
    uint8_t call(uint8_t function, std::vector<uint8_t> prefix, const std::string& atariPath, uint8_t cmd5 = 0) {
        dt.fromSt = prefix;
        dt.fromSt.insert(dt.fromSt.end(), atariPath.begin(), atariPath.end());
        dt.fromSt.push_back(0);

        uint8_t cmd[ACSI_CMD_SIZE] = {0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, function, cmd5};
        dt.lastStatus = 0xff;
        td->processCommand(cmd);
        return dt.lastStatus;
    }

    // names in the root dir of the drive, as Fsfirst / Fsnext report them (they get them from libdospath)
    std::vector<std::string> list(void) {
        std::vector<std::string> names;
        SearchParams sp;
        sp.path = drive + "/*.*";
        sp.attribs = 0xff;
        sp.addUpDir = false;
        sp.internal = NULL;

        DiskItem di;
        while(ldp_findFirstAndNext(sp, di)) {
            names.push_back(di.name);
        }
        return names;
    }

    uint8_t fattribGet(const std::string& p)                { return call(GEMDOS_Fattrib, {0, 0}, p); }
    uint8_t fattribSet(const std::string& p, uint8_t a)     { return call(GEMDOS_Fattrib, {1, a}, p); }
};

TEST_CASE("translated disk: '.NAME' created by the Atari isn't hidden, like on TOS - host dot files still are")
{
    TranslatedDiskHarness h;
    h.touch(".HOSTDOT");                                        // made on the host - Mac / Unix convention: hidden

    uint8_t handle = h.call(GEMDOS_Fcreate, {0}, "D:\\.HID");
    REQUIRE(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(h.fattribGet("D:\\.HID") == FA_ARCHIVE);              // TOS: a normal file
    CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\.DIR") == E_OK);
    CHECK(h.fattribGet("D:\\.DIR") == FA_DIR);

    CHECK(h.fattribGet("D:\\.HOSTDOT") == (FA_HIDDEN | FA_ARCHIVE));
    CHECK(h.fattribSet("D:\\.HOSTDOT", FA_ARCHIVE) == FA_ARCHIVE);  // the Atari can unhide it
    CHECK(h.fattribGet("D:\\.HOSTDOT") == FA_ARCHIVE);
    CHECK(h.fattribSet("D:\\.HOSTDOT", FA_HIDDEN | FA_ARCHIVE) == (FA_HIDDEN | FA_ARCHIVE));   // and hide it again
    CHECK(h.fattribGet("D:\\.HOSTDOT") == (FA_HIDDEN | FA_ARCHIVE));
}

TEST_CASE("translated disk: Fattrib reports dir, read only (write permission), hidden (leading dot), archive")
{
    TranslatedDiskHarness h;
    h.touch("NORMAL");
    h.touch("RDONLY", 0444);
    h.touch(".HIDDEN");
    REQUIRE(mkdir(h.host("SUBDIR").c_str(), 0755) == 0);

    // files without the user.atari.attribs extended attribute are 'archive' - like new files on TOS 1.04+
    CHECK(h.fattribGet("D:\\NORMAL")    == FA_ARCHIVE);
    CHECK(h.fattribGet("D:\\RDONLY")    == (FA_READONLY | FA_ARCHIVE));   // used to be 0 - read only was never reported
    CHECK(h.fattribGet("D:\\.HIDDEN")   == (FA_HIDDEN | FA_ARCHIVE));     // used to be 0 - only Fsfirst knew the '.' rule
    CHECK(h.fattribGet("D:\\SUBDIR")    == FA_DIR);
    CHECK(h.fattribGet("D:\\NOPE")      == (uint8_t) EFILNF);   // used to be EINTRN
    CHECK(h.fattribGet("D:\\NODIR\\NOPE") == (uint8_t) EFILNF);
}

TEST_CASE("translated disk: Fattrib set - read only changes write permission, the rest in an extended attribute")
{
    TranslatedDiskHarness h;
    h.touch("FILE", 0664);
    REQUIRE(mkdir(h.host("DIR").c_str(), 0755) == 0);

    CHECK(h.fattribSet("D:\\FILE", FA_READONLY) == FA_READONLY);    // like TOS: returns the new attributes
    CHECK(h.modeOf("FILE") == 0444);
    CHECK(h.fattribGet("D:\\FILE") == FA_READONLY);

    CHECK(h.fattribSet("D:\\FILE", 0) == 0);
    CHECK(h.modeOf("FILE") == 0644);

    CHECK(h.fattribSet("D:\\FILE", FA_HIDDEN) == FA_HIDDEN);        // kept in user.atari.attribs (ext4 here)
    CHECK(h.fattribGet("D:\\FILE") == FA_HIDDEN);

    CHECK(h.fattribSet("D:\\FILE", FA_DIR) == (uint8_t) EACCDN);    // a file can't become a dir or a label
    CHECK(h.fattribSet("D:\\FILE", FA_VOLUME) == (uint8_t) EACCDN);
    CHECK(h.fattribGet("D:\\FILE") == FA_HIDDEN);

    CHECK(h.fattribSet("D:\\DIR", FA_ARCHIVE) == (FA_DIR | FA_ARCHIVE));   // dirs like on TOS 4
    CHECK(h.fattribGet("D:\\DIR") == (FA_DIR | FA_ARCHIVE));
}

TEST_CASE("translated disk: read only file can't be opened for writing, overwritten by Fcreate or deleted")
{
    TranslatedDiskHarness h;
    h.touch("RDONLY", 0444);

    CHECK(h.call(GEMDOS_Fopen, {1}, "D:\\RDONLY") == (uint8_t) EACCDN);    // write
    CHECK(h.call(GEMDOS_Fopen, {2}, "D:\\RDONLY") == (uint8_t) EACCDN);    // read / write
    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "D:\\RDONLY");              // read is fine
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);

    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\RDONLY") == (uint8_t) EACCDN);

    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\RDONLY") == (uint8_t) EACCDN);   // used to be deleted - dir is writable
    CHECK(access(h.host("RDONLY").c_str(), F_OK) == 0);

    REQUIRE(chmod(h.host("RDONLY").c_str(), 0644) == 0);                    // not read only anymore - can be deleted
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\RDONLY") == E_OK);
}

TEST_CASE("translated disk: Fcreate with read only attribute - file is read only, but the returned handle works")
{
    TranslatedDiskHarness h;

    uint8_t handle = h.call(GEMDOS_Fcreate, {FA_READONLY}, "D:\\NEWFILE");
    CHECK(handle < 0x80);                                       // got handle (on FAT, reopening used to fail for non-root)
    CHECK(h.modeOf("NEWFILE") == (h.modeOf("NEWFILE") & ~0222));
    CHECK(h.fattribGet("D:\\NEWFILE") == (FA_READONLY | FA_ARCHIVE));    // TOS 1.04+ sets archive on new files
    h.call(GEMDOS_Fclose, {}, "", handle);
}

TEST_CASE("translated disk: file created on the host while the dir is cached - open, attributes, delete by its 8.3 name")
{
    TranslatedDiskHarness h;
    h.touch("OTHER.TXT");
    CHECK(h.fattribGet("D:\\OTHER.TXT") == FA_ARCHIVE);        // the drive's root dir is cached now

    h.touch("Game.prg");                                        // e.g. saved by a Mac app - not in the cache

    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "D:\\GAME.PRG");
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);

    CHECK(h.fattribGet("D:\\GAME.PRG") == FA_ARCHIVE);

    // what Fsfirst / Fsnext list - on a case-insensitive filesystem (APFS) it used to be 'GAME~1.PRG', as opening
    // 'GAME.PRG' had made the name from the ST the long name of the short name 'GAME.PRG'
    std::vector<std::string> names = h.list();
    CHECK(std::count(names.begin(), names.end(), "GAME.PRG") == 1);
    CHECK(std::count(names.begin(), names.end(), "GAME~1.PRG") == 0);

    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\GAME.PRG") == E_OK);
    CHECK(access(h.host("Game.prg").c_str(), F_OK) != 0);       // the real file is gone
}

TEST_CASE("translated disk: lower case path from the ST - every part of it is found, like on TOS")
{
    TranslatedDiskHarness h;
    REQUIRE(mkdir(h.host("Sub").c_str(), 0755) == 0);
    h.touch("Sub/File.txt");

    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "D:\\sub\\file.txt");    // used to fail on Linux - only the last part was looked up in other case
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);

    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\sub\\file.txt") == E_OK);
    CHECK(access(h.host("Sub/File.txt").c_str(), F_OK) != 0);
}

// names in a host dir exactly as stored - on a case-insensitive filesystem access() can't tell 'A.TXT' from 'a.txt'
static std::vector<std::string> hostNames(const std::string& dirPath)
{
    std::vector<std::string> names;
    DIR* dir = opendir(dirPath.c_str());
    REQUIRE(dir != NULL);
    while(struct dirent* de = readdir(dir)) {
        std::string n = de->d_name;
        if(n != "." && n != "..") {
            names.push_back(n);
        }
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}

static uint8_t frename(TranslatedDiskHarness& h, const std::string& from, const std::string& to)
{
    std::string both = from + std::string(1, '\0') + to;       // the ST sends both names, each ending with 0
    return h.call(GEMDOS_Frename, {}, both);
}

TEST_CASE("translated disk: abandoned searches don't use up the search slots")
{
    // Fsfirst() with an exact name, no Fsnext() to the end - e.g. 'does this file exist?'. Each DTA address kept its
    // slot, after 32 of them every Fsfirst() returned EFILNF (found by test_ce/test_filesystem in ce_hatari).
    TranslatedDiskHarness h;
    h.touch("FILE.TXT");

    for(int i=0; i<100; i++) {
        uint8_t dtaHi = 0x10 + (i >> 8), dtaLo = i & 0xff;     // DTA 0x00 0x10+ ii 0x00 - all different
        INFO("Fsfirst #" << i);
        REQUIRE(h.call(GEMDOS_Fsfirst, {0, dtaHi, dtaLo, 0, 0x07}, "D:\\FILE.TXT") == E_OK);
    }
}

TEST_CASE("translated disk: Atari date / time to host time keeps the hour in summer (DST)")
{
    const char *oldTz = getenv("TZ");
    std::string savedTz = oldTz ? oldTz : "";
    setenv("TZ", "Europe/Bratislava", 1);
    tzset();

    uint16_t atariTime = (12 << 11) | (34 << 5) | (56 / 2);    // 12:34:56
    uint16_t atariDate = ((2001 - 1980) << 9) | (5 << 5) | 17;   // 2001-05-17 - summer time
    struct tm t;
    Utils::fileDateTimeToHostTime(atariDate, atariTime, &t);
    time_t tt = mktime(&t);
    struct tm back;
    localtime_r(&tt, &back);
    CHECK(back.tm_hour == 12);
    CHECK(back.tm_min == 34);
    CHECK(Utils::fileTimeToAtariTime(&back) == atariTime);
    CHECK(Utils::fileTimeToAtariDate(&back) == atariDate);

    if(oldTz) setenv("TZ", savedTz.c_str(), 1); else unsetenv("TZ");
    tzset();
}

TEST_CASE("translated disk: Frename doesn't replace an existing file or dir")
{
    TranslatedDiskHarness h;
    h.touch("A.TXT");
    h.touch("B.TXT");
    REQUIRE(system(("echo keep > '" + h.host("B.TXT") + "'").c_str()) == 0);
    REQUIRE(mkdir(h.host("DIR").c_str(), 0755) == 0);

    CHECK(frename(h, "D:\\A.TXT", "D:\\B.TXT") == (uint8_t) EACCDN);     // used to replace B.TXT
    CHECK(frename(h, "D:\\A.TXT", "D:\\DIR") == (uint8_t) EACCDN);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"A.TXT", "B.TXT", "DIR"}));

    FILE* f = fopen(h.host("B.TXT").c_str(), "r");
    REQUIRE(f != NULL);
    char buf[8] = {0};
    CHECK(fgets(buf, sizeof(buf), f) != NULL);
    fclose(f);
    CHECK(std::string(buf) == "keep\n");

    CHECK(frename(h, "D:\\A.TXT", "D:\\A.TXT") == (uint8_t) EACCDN);     // its own name - EACCDN like TOS
    CHECK(frename(h, "D:\\A.TXT", "D:\\a.txt") == (uint8_t) EACCDN);     // the same Atari name
    CHECK(frename(h, "D:\\A.TXT", "D:\\C.TXT") == E_OK);                 // new name - fine
    CHECK(hostNames(h.drive) == std::vector<std::string>({"B.TXT", "C.TXT", "DIR"}));
}

TEST_CASE("translated disk: Frename to the same name in other case - renamed, also on a case-insensitive filesystem")
{
    TranslatedDiskHarness h;
    h.touch("LongerName.txt");                                  // short name LONGER~1.TXT

    // like TOS, the new name is cut to 8.3 - before, the long 'LONGERNAME.TXT' was created (on APFS it already exists
    // - the same file, not another one)
    CHECK(frename(h, "D:\\LONGER~1.TXT", "D:\\LONGERNAME.TXT") == E_OK);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"LONGERNA.TXT"}));

}

//-----------------------------------------------------------------------------------------------------------------
// GEMDOS like TOS (found by test_ce/test_filesystem in ce_hatari, native TOS floppy vs CE drive)

TEST_CASE("translated disk: names are cut to 8.3 like TOS does")
{
    std::string p = "LONGFILENAME.TXT/NAME.TEXT/A.B.C/NAME./SP CE.TXT/../.HIDDEN/*.*/FILENAME.*2";
    TranslatedDisk::cutNamesTo83(p);
    CHECK(p == "LONGFILE.TXT/NAME.TEX/A.B/NAME/SP/../.HID/*.*/FILENAME.*2");

    p = "C:/DIR/LONGDIRNAME";
    TranslatedDisk::cutNamesTo83(p);
    CHECK(p == "C:/DIR/LONGDIRN");

    TranslatedDiskHarness h;                                    // created with the cut name, found by it
    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\LONGFILENAME.TXT") != EACCDN);
    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\SP CE.TXT") != EACCDN);    // a space ends the name - it used to be '_'
    CHECK(hostNames(h.drive) == std::vector<std::string>({"LONGFILE.TXT", "SP"}));
    CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\LONGDIRNAME") == E_OK);
    struct stat st;
    CHECK(stat(h.host("LONGDIRN").c_str(), &st) == 0);
}

TEST_CASE("translated disk: Fsfirst attributes, wildcards and errors like TOS")
{
    TranslatedDiskHarness h;
    h.touch("FILE.TXT");
    h.touch("NOEXT");
    h.touch(".hidden");                                         // hidden on the host
    REQUIRE(mkdir(h.host("DIR").c_str(), 0755) == 0);

    auto count = [&](const std::string& spec, uint8_t attr) {   // items found in the root by Fsfirst + Fsnext
        uint8_t st = h.call(GEMDOS_Fsfirst, {0, 0x20, 0, 0, attr}, spec);
        if(st != E_OK) return -(int) (int8_t) st;               // error as positive number, e.g. 33 for EFILNF
        uint8_t cmd[ACSI_CMD_SIZE] = {0x1f, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GEMDOS_Fsnext, 0, 0x20, 0, 0, 0, 0};
        h.td->processCommand(cmd);
        return (int) ((h.dt.sentByte(0) << 8) | h.dt.sentByte(1));
    };

    CHECK(count("D:\\*.*", 0x00) == 2);                       // FILE.TXT, NOEXT - not the dir, not the hidden one
    CHECK(count("D:\\*.*", 0x02) == 3);                       // + hidden
    CHECK(count("D:\\*.*", 0x10) == 3);                       // + DIR
    CHECK(count("D:\\DIR", 0x00) == -(int) (int8_t) EFILNF);  // dir by its exact name - only with FA_DIR
    CHECK(count("D:\\DIR", 0x10) == 1);
    CHECK(count("D:\\*", 0x10) == 2);                         // only names without extension: NOEXT, DIR
    CHECK(count("D:\\FILE.*X", 0x00) == 1);                   // '*' fills the rest of the field - matches TXT
    CHECK(count("D:\\????????.???", 0x00) == 2);              // '?' matches the padding too
    CHECK(count("D:\\NOPE\\*.*", 0x00) == -(int) (int8_t) EPTHNF);
    CHECK(count("D:\\FILE.TXT\\*.*", 0x00) == -(int) (int8_t) EPTHNF);
    CHECK(count("D:\\DIR\\*.*", 0x08) == -(int) (int8_t) EFILNF);  // label only in the root
    CHECK(count("D:\\*.*", 0x08) == 1);
    CHECK(h.dt.sentByte(2) == FA_VOLUME);
}

TEST_CASE("translated disk: Dsetpath accepts only existing dirs, stays in the root, stores upper case")
{
    TranslatedDiskHarness h;
    REQUIRE(mkdir(h.host("ONE").c_str(), 0755) == 0);
    REQUIRE(mkdir(h.host("ONE/TWO").c_str(), 0755) == 0);
    h.touch("ONE/AFILE");

    h.call(GEMDOS_Dsetdrv, {}, "", 3);                          // D: is the current drive
    auto dsetpath = [&](const std::string& p) { return h.call(GEMDOS_Dsetpath, {}, p); };
    auto dgetpath = [&]() {
        uint8_t cmd[ACSI_CMD_SIZE] = {0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GEMDOS_Dgetpath, 4};    // drive D: = 3 + 1
        h.dt.clear();
        h.td->processCommand(cmd);
        std::string s;
        for(uint32_t i=0; h.dt.sentByte(i) != 0 && h.dt.sentByte(i) != 0xff; i++) s += (char) h.dt.sentByte(i);
        return s;
    };

    CHECK(dsetpath("D:\\one\\two") == E_OK);
    CHECK(dgetpath() == "\\ONE\\TWO");
    CHECK(dsetpath("D:\\ONE\\AFILE") == (uint8_t) EPTHNF);     // a file
    CHECK(dsetpath("D:\\ONE\\NOPE\\..\\TWO") == (uint8_t) EPTHNF);     // missing dir in the middle
    CHECK(dsetpath("..\\..\\..") == (uint8_t) EPTHNF);                // above the root
    CHECK(dgetpath() == "\\ONE\\TWO");                        // failed calls don't change it
    CHECK(dsetpath("..") == E_OK);
    CHECK(dgetpath() == "\\ONE");
    CHECK(dsetpath("TWO\\") == E_OK);                           // relative, trailing backslash
    CHECK(dgetpath() == "\\ONE\\TWO");
    CHECK(dsetpath("\\") == E_OK);
    CHECK(dsetpath("..") == (uint8_t) EPTHNF);
}

TEST_CASE("translated disk: Fopen path checks, wildcard and X:name like TOS")
{
    TranslatedDiskHarness h;
    REQUIRE(mkdir(h.host("SUB").c_str(), 0755) == 0);
    h.touch("SUB/IN.TXT");
    h.call(GEMDOS_Dsetdrv, {}, "", 3);
    REQUIRE(h.call(GEMDOS_Dsetpath, {}, "\\") == E_OK);

    auto fopen = [&](const std::string& p) {                    // 1 = opened (and closed again), else the error
        uint8_t st = h.call(GEMDOS_Fopen, {0}, p);
        if(st < 0x80) {
            h.call(GEMDOS_Fclose, {}, "", st);
            return (uint8_t) 1;
        }
        return st;
    };

    CHECK(fopen("SUB\\IN.TXT")   == 1);
    CHECK(fopen("SUB")            == (uint8_t) EFILNF);        // a dir
    CHECK(fopen("SUB\\IN.TXT\\") == (uint8_t) EFILNF);        // trailing backslash
    CHECK(fopen("")               == (uint8_t) EFILNF);
    CHECK(fopen("SUB/IN.TXT")     == (uint8_t) EFILNF);        // '/' isn't a separator on TOS
    CHECK(fopen("SUB\\\\IN.TXT")  == (uint8_t) EFILNF);        // empty name in the middle
    CHECK(fopen("SUB\\IN.*")     == 1);                       // the first matching file
    CHECK(fopen("SUB\\X*.*")     == (uint8_t) EFILNF);

    REQUIRE(h.call(GEMDOS_Dsetpath, {}, "\\SUB") == E_OK);
    REQUIRE(h.call(GEMDOS_Dsetpath, {}, "\\") == E_OK);
    REQUIRE(h.call(GEMDOS_Dsetpath, {}, "D:\\SUB") == E_OK);
    CHECK(fopen("D:IN.TXT")       == 1);                       // relative to D:'s current path (it used to be the root)
}

TEST_CASE("translated disk: Dcreate / Ddelete / Frename error codes like TOS")
{
    TranslatedDiskHarness h;
    REQUIRE(mkdir(h.host("PARENT").c_str(), 0755) == 0);
    REQUIRE(mkdir(h.host("PARENT/CHILD").c_str(), 0755) == 0);
    h.touch("FILE");
    h.touch("RDONLY", 0444);

    CHECK(h.call(GEMDOS_Dcreate, {}, "") == (uint8_t) EPTHNF);   // these used to be EACCDN
    CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\.") == (uint8_t) EPTHNF);
    CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\PARENT\\..") == (uint8_t) EPTHNF);
    CHECK(h.call(GEMDOS_Ddelete, {}, "D:\\NOPE") == (uint8_t) EPTHNF);
    CHECK(h.call(GEMDOS_Ddelete, {}, "D:\\FILE") == (uint8_t) EPTHNF);
    CHECK(h.call(GEMDOS_Ddelete, {}, "D:\\PARENT") == (uint8_t) EACCDN);   // not empty

    REQUIRE(h.call(GEMDOS_Ddelete, {}, "D:\\PARENT\\CHILD") == E_OK);
    REQUIRE(mkdir(h.host("PARENT/CHILD").c_str(), 0755) == 0);
    CHECK(h.call(GEMDOS_Ddelete, {}, "D:\\PARENT\\CHILD\\..") == (uint8_t) EACCDN);  // used to delete the empty parent
    struct stat st;
    CHECK(stat(h.host("PARENT").c_str(), &st) == 0);

    CHECK(frename(h, "D:\\RDONLY", "D:\\RENAMED") == (uint8_t) EACCDN);      // read only file stays
    CHECK(access(h.host("RDONLY").c_str(), F_OK) == 0);
}

TEST_CASE("translated disk: TOS 4 error codes when CE_DD reported TOS 4.xx, also after a ce_cores restart")
{
    TranslatedDiskHarness h;
    char tmplData[] = "/tmp/ce_test_data_XXXXXX";
    REQUIRE(mkdtemp(tmplData) != NULL);
    dotEnv["DATA_DIR"] = tmplData;                              // the saved client state goes there

    uint8_t mac[6] = {0xCA, 0x4E, 0x3E, 0x01, 0x02, 0x04};
    Settings settings(mac);
    settings.setString("PATH_GEM_D", h.drive.c_str());
    h.td->resetClientState();
    h.td->setMac(mac);

    REQUIRE(mkdir(h.host("DIR").c_str(), 0755) == 0);
    h.touch("FILE");
    h.call(GEMDOS_Dsetdrv, {}, "", 3);

    auto all = [&](bool tos4) {
        uint8_t P = (uint8_t) EPTHNF, F = (uint8_t) EFILNF, A = (uint8_t) EACCDN, B = (uint8_t) EBADRQ;
        CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\.") == (tos4 ? A : P));
        CHECK(h.call(GEMDOS_Dcreate, {}, "") == (tos4 ? B : P));
        CHECK(h.call(GEMDOS_Dcreate, {}, "D:\\A*") == (tos4 ? B : A));
        CHECK(h.call(GEMDOS_Ddelete, {}, "D:\\FILE") == (tos4 ? A : P));
        CHECK(h.call(GEMDOS_Fopen, {0}, "D:\\DIR") == (tos4 ? A : F));
        CHECK(h.call(GEMDOS_Fopen, {0}, "") == (tos4 ? B : F));
        CHECK(h.call(GEMDOS_Fopen, {0}, "D:\\FILE\\") == (tos4 ? P : F));
        CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\DIR") == (tos4 ? A : F));
        CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\NODIR\\X") == (tos4 ? P : F));
        CHECK(h.fattribGet("D:\\NODIR\\X") == (tos4 ? P : F));
        CHECK(h.call(GEMDOS_Dsetpath, {}, "D:\\FILE") == (tos4 ? A : P));
        CHECK(h.call(GEMDOS_Dsetpath, {}, "D:\\..") == (tos4 ? E_OK : P));     // TOS 4 stays in the root
    };

    h.hwConfig.tosVersion = 0x404;                              // a space ends only the name part on TOS 4
    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\SP CE.TXT") < 0x80);
    struct stat st;
    CHECK(stat(h.host("SP.TXT").c_str(), &st) == 0);
    h.hwConfig.tosVersion = 0;

    all(false);                                                 // tosVersion 0 (not known) - like TOS 1.04 - 3.06
    h.hwConfig.tosVersion = 0x306;
    all(false);
    h.hwConfig.tosVersion = 0x404;
    all(true);
    REQUIRE(h.call(GEMDOS_Dsetpath, {}, "D:\\DIR") == E_OK);  // saves the client state - with the TOS version

    delete h.td;                                                // ce_cores restarted - TOS version from the saved state
    h.hwConfig.tosVersion = 0;
    h.td = new TranslatedDisk(&h.dt, &h.hwConfig);
    h.td->resetClientState();
    h.td->setMac(mac);
    CHECK(h.hwConfig.tosVersion == 0x404);
    all(true);

    system((std::string("rm -rf ") + tmplData).c_str());
}

TEST_CASE("translated disk: a copy of the DTA continues the search, the original too")
{
    TranslatedDiskHarness h;
    for(int i=0; i<5; i++) h.touch("F" + std::to_string(i));

    auto fsnext = [&](uint8_t index) {                          // DTA 0x00200000 is the search id, returns items sent
        uint8_t cmd[ACSI_CMD_SIZE] = {0x1f, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GEMDOS_Fsnext, 0, 0x20, 0, 0, 0, index};
        h.dt.clear();
        h.td->processCommand(cmd);
        return h.dt.lastStatus == E_OK ? (int) h.dt.sentByte(1) : -1;
    };

    REQUIRE(h.call(GEMDOS_Fsfirst, {0, 0x20, 0, 0, 0}, "D:\\*.*") == E_OK);
    CHECK(fsnext(0) == 5);
    CHECK(fsnext(5) == -1);                                     // the copy got to the end
    uint8_t last[ACSI_CMD_SIZE] = {0x1f, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GD_CUSTOM_Fsnext_last, 0, 0x20, 0, 0};
    h.td->processCommand(last);
    CHECK(fsnext(2) == 3);                                      // the original continues from item 2
}

// config drive C: served from a temp dir (in real life BIN_DIR/configdrive or the source tree), generated .INF files
// in another temp dir - like CONFIG_DRIVE_DIR and DATA_DIR/configdrive_inf
struct ConfigDriveHarness {
    std::string oldConfigDrive, oldInfDir;
    std::string configDrive, infDir;
    TranslatedDiskHarness *h;

    ConfigDriveHarness() {
        char tmplC[] = "/tmp/ce_test_cfg_XXXXXX";
        char tmplI[] = "/tmp/ce_test_inf_XXXXXX";
        REQUIRE(mkdtemp(tmplC) != NULL);
        REQUIRE(mkdtemp(tmplI) != NULL);
        configDrive = tmplC;
        infDir      = tmplI;

        oldConfigDrive          = CONFIG_DRIVE_PATH;
        oldInfDir               = CONFIG_DRIVE_INF_DIR;
        CONFIG_DRIVE_PATH       = configDrive;
        CONFIG_DRIVE_INF_DIR    = infDir;

        REQUIRE(mkdir((configDrive + "/drivers").c_str(), 0755) == 0);
        writeFile(configDrive + "/drivers/ce_dd.prg", "driver");
        writeFile(configDrive + "/readme.txt", "readme");

        h = new TranslatedDiskHarness();        // D: is the writable drive

        uint8_t mac[6] = {0};                   // config drive on C: (default is O:)
        Settings s(mac);
        s.setChar("DRIVELETTER_CONFDRIVE", 'C');
        h->td->loadSettings();
        h->td->findAttachedDisks();
        REQUIRE(std::string(h->td->driveGetHostPath(2)) == configDrive);
    }

    ~ConfigDriveHarness() {
        delete h;
        CONFIG_DRIVE_PATH    = oldConfigDrive;
        CONFIG_DRIVE_INF_DIR = oldInfDir;
        std::string cmd = "rm -rf '" + configDrive + "' '" + infDir + "'";
        system(cmd.c_str());
    }

    static void writeFile(const std::string& path, const char* content) {
        FILE *f = fopen(path.c_str(), "w");
        REQUIRE(f != NULL);
        fputs(content, f);
        fclose(f);
    }

    static std::string readFile(const std::string& path) {
        FILE *f = fopen(path.c_str(), "r");
        if(!f) {
            return "<missing>";
        }
        char bfr[256] = {0};
        size_t n = fread(bfr, 1, sizeof(bfr) - 1, f);
        fclose(f);
        return std::string(bfr, n);
    }

    bool exists(const std::string& rel) { return access((configDrive + "/" + rel).c_str(), F_OK) == 0; }
};

TEST_CASE("translated disk: config drive can be read, but the ST can't change anything on it")
{
    ConfigDriveHarness c;
    TranslatedDiskHarness& h = *c.h;
    const uint8_t denied = (uint8_t) EACCDN;

    // reading works
    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "C:\\DRIVERS\\CE_DD.PRG");
    REQUIRE(handle < 0x80);
    CHECK(h.fattribGet("C:\\README.TXT") == FA_ARCHIVE);

    // date / time of a file from config drive: get works, set doesn't
    CHECK(h.call(GEMDOS_Fdatime, {}, "", handle) == E_OK);
    CHECK(h.call(GEMDOS_Fdatime, {}, "", handle | 0x80) == denied);
    h.call(GEMDOS_Fclose, {}, "", handle);

    // writing doesn't
    CHECK(h.call(GEMDOS_Fopen,   {1}, "C:\\README.TXT") == denied);           // write
    CHECK(h.call(GEMDOS_Fopen,   {2}, "C:\\README.TXT") == denied);           // read / write
    CHECK(h.call(GEMDOS_Fcreate, {0}, "C:\\README.TXT") == denied);           // overwrite
    CHECK(h.call(GEMDOS_Fcreate, {0}, "C:\\NEW.TXT")    == denied);           // new file
    CHECK(h.call(GEMDOS_Fdelete, {},  "C:\\DRIVERS\\CE_DD.PRG") == denied);
    CHECK(h.call(GEMDOS_Dcreate, {},  "C:\\NEWDIR")     == denied);
    CHECK(h.call(GEMDOS_Ddelete, {},  "C:\\DRIVERS")    == denied);
    CHECK(h.fattribSet("C:\\README.TXT", FA_READONLY)   == denied);

    std::string old = "C:\\README.TXT";
    std::vector<uint8_t> oldName(old.begin(), old.end());
    oldName.push_back(0);
    CHECK(h.call(GEMDOS_Frename, oldName, "C:\\RENAMED.TXT") == denied);     // within config drive
    CHECK(h.call(GEMDOS_Frename, oldName, "D:\\MOVED.TXT")   == denied);     // out of it

    h.touch("FROMD.TXT");
    std::string fromD = "D:\\FROMD.TXT";
    std::vector<uint8_t> fromDName(fromD.begin(), fromD.end());
    fromDName.push_back(0);
    CHECK(h.call(GEMDOS_Frename, fromDName, "C:\\FROMD.TXT") == denied);     // into it

    // nothing changed
    CHECK(c.readFile(c.configDrive + "/readme.txt") == "readme");
    CHECK(c.readFile(c.configDrive + "/drivers/ce_dd.prg") == "driver");
    CHECK(!c.exists("NEW.TXT"));
    CHECK(!c.exists("NEWDIR"));
    CHECK(!c.exists("RENAMED.TXT"));
    CHECK(!c.exists("FROMD.TXT"));
    CHECK(access(h.host("FROMD.TXT").c_str(), F_OK) == 0);
    CHECK(c.h->modeOf("FROMD.TXT") == 0644);                                  // (D: is still a normal, writable drive)
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\FROMD.TXT") == E_OK);
}

TEST_CASE("translated disk: generated DESKTOP.INF / NEWDESK.INF are in root of config drive, read only too")
{
    ConfigDriveHarness c;
    TranslatedDiskHarness& h = *c.h;

    c.writeFile(c.infDir + "/NEWDESK.INF", "#a000000\r\n");

    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "C:\\NEWDESK.INF");
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);

    handle = h.call(GEMDOS_Fopen, {0}, "C:\\newdesk.inf");                    // any case, like TOS
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);

    CHECK(h.call(GEMDOS_Fopen, {0}, "C:\\DESKTOP.INF") == (uint8_t) EFILNF);   // not generated (TOS 2+) - not there
    CHECK(h.call(GEMDOS_Fopen, {1}, "C:\\NEWDESK.INF") == (uint8_t) EACCDN);
    CHECK(h.call(GEMDOS_Fdelete, {}, "C:\\NEWDESK.INF") == (uint8_t) EACCDN);
    CHECK(c.readFile(c.infDir + "/NEWDESK.INF") == "#a000000\r\n");

    // only in the root - elsewhere it's a normal (read only) file of the config drive
    CHECK(h.call(GEMDOS_Fopen, {0}, "C:\\DRIVERS\\NEWDESK.INF") == (uint8_t) EFILNF);
}

TEST_CASE("translated disk: the config drive's root leaves out programs whose host side isn't there")
{
    ConfigDriveHarness c;
    TranslatedDiskHarness& h = *c.h;
    for(const char *n : { "/ce_doom.prg", "/ce_brows.prg", "/ce_video.ttp", "/ce_audio.ttp", "/drivers/ce_doom.prg" }) {
        c.writeFile(c.configDrive + n, "prg");
    }

    HostTools::setStateForTests(HostTools::DOOM,   0);          // missing
    HostTools::setStateForTests(HostTools::CHROME, 1);          // there
    HostTools::setStateForTests(HostTools::FFMPEG, -1);         // not checked yet - shown

    auto found = [&](const char *path) {                        // Fsfirst for exactly this name: DTA, attributes, path
        return h.call(GEMDOS_Fsfirst, {0, 0, 0x10, 0, 0x07}, path) == E_OK;
    };
    CHECK(!found("C:\\CE_DOOM.PRG"));
    CHECK(!found("C:\\ce_doom.prg"));
    CHECK(found("C:\\CE_BROWS.PRG"));
    CHECK(found("C:\\CE_VIDEO.TTP"));
    CHECK(found("C:\\CE_AUDIO.TTP"));
    CHECK(found("C:\\README.TXT"));
    CHECK(found("C:\\DRIVERS\\CE_DOOM.PRG"));                 // only the root

    HostTools::setStateForTests(HostTools::FFMPEG, 0);
    CHECK(!found("C:\\CE_VIDEO.TTP"));
    CHECK(!found("C:\\CE_AUDIO.TTP"));

    h.touch("CE_DOOM.PRG");                                     // other drives: everything
    CHECK(h.call(GEMDOS_Fsfirst, {0, 0, 0x10, 0, 0x07}, "D:\\CE_DOOM.PRG") == E_OK);

    for(int t=0; t<HostTools::TOOL_COUNT; t++) {
        HostTools::setStateForTests((HostTools::Tool) t, -1);
    }
}

//-----------------------------------------------------------------------------------------------------------------
// ce_cores restarted (or the device reconnected) while the ST keeps running - CE_DD won't tell us its current drive
// and paths again, so continue with the ones saved for this device (MAC)

TEST_CASE("translated disk: current drive & path survive ce_cores restart, ST reset drops them")
{
    TranslatedDiskHarness h;

    std::string oldDataDir = dotEnv["DATA_DIR"], oldInfDir = CONFIG_DRIVE_INF_DIR;
    char tmplData[] = "/tmp/ce_test_data_XXXXXX";
    REQUIRE(mkdtemp(tmplData) != NULL);
    std::string dataDir = tmplData;
    dotEnv["DATA_DIR"]      = dataDir;
    CONFIG_DRIVE_INF_DIR    = dataDir;          // onInitialize() writes DESKTOP.INF there

    uint8_t mac[6] = {0xCA, 0x4E, 0x3E, 0x01, 0x02, 0x03};
    Settings s(mac);
    s.setString("PATH_GEM_D", h.drive.c_str());

    REQUIRE(mkdir(h.host("TESTS").c_str(), 0755) == 0);
    h.touch("TESTS/X.TXT");

    // device connects, ST goes to D:\TESTS
    h.td->resetClientState();
    h.td->setMac(mac);
    h.call(GEMDOS_Dsetdrv, {}, "", 3);
    CHECK(h.call(GEMDOS_Dsetpath, {}, "\\TESTS") == E_OK);
    CHECK(h.fattribGet("X.TXT") == FA_ARCHIVE);                          // found relative to current path

    // ce_cores restarted - device connects again, ST still in D:\TESTS
    delete h.td;
    h.td = new TranslatedDisk(&h.dt, &h.hwConfig);
    h.td->resetClientState();
    h.td->setMac(mac);

    CHECK(h.call(GEMDOS_Dgetdrv, {}, "") == 3);
    CHECK(h.fattribGet("X.TXT") == FA_ARCHIVE);

    // same device reconnects without restart - same thing
    h.td->resetClientState();
    h.td->setMac(mac);
    CHECK(h.call(GEMDOS_Dgetdrv, {}, "") == 3);

    // ST reset - CE_DD initializes, TOS is in roots again; restart after that must not bring D:\TESTS back
    h.call(GD_CUSTOM_initialize, {0x01, 0x04, 0, 1, 0, 3}, "");
    delete h.td;
    h.td = new TranslatedDisk(&h.dt, &h.hwConfig);
    h.td->resetClientState();
    h.td->setMac(mac);

    CHECK(h.call(GEMDOS_Dgetdrv, {}, "") == E_NOTHANDLED);      // on A: - not ours
    h.call(GEMDOS_Dsetdrv, {}, "", 3);
    CHECK(h.fattribGet("X.TXT") != 0);                          // D:\ root, no X.TXT there - error

    dotEnv["DATA_DIR"]      = oldDataDir;
    CONFIG_DRIVE_INF_DIR    = oldInfDir;
    std::string cmd = "rm -rf '" + dataDir + "'";             // settings of this MAC are in h.settingsDir - removed by h
    system(cmd.c_str());
}

TEST_CASE("translated disk: boot drive chosen in CE_DD is stored per device, getConfig returns it at byte 29")
{
    TranslatedDiskHarness h;
    uint8_t mac[6] = {0xCA, 0x4E, 0x3E, 0x01, 0x02, 0x04};
    h.td->setMac(mac);

    CHECK(h.call(GD_CUSTOM_getConfig, {}, "") == E_OK);
    CHECK(h.dt.sentByte(29) == 0);                              // nothing chosen yet

    CHECK(h.call(GD_CUSTOM_setBootDrive, {}, "", 2) == E_OK);   // C:
    CHECK(h.call(GD_CUSTOM_getConfig, {}, "") == E_OK);
    CHECK(h.dt.sentByte(29) == 'C');
    CHECK(h.dt.sentByte(4) == 14);                              // the rest stays: config drive O:
    CHECK(((h.dt.sentByte(25) << 8) | h.dt.sentByte(26)) == TRANSLATEDDISK_VERSION);

    // ce_cores restarted - still there (settings of this MAC)
    delete h.td;
    h.td = new TranslatedDisk(&h.dt, &h.hwConfig);
    h.td->setMac(mac);
    CHECK(h.call(GD_CUSTOM_getConfig, {}, "") == E_OK);
    CHECK(h.dt.sentByte(29) == 'C');

    // another device doesn't get it
    uint8_t mac2[6] = {0xCA, 0x4E, 0x3E, 0x01, 0x02, 0x05};
    h.td->setMac(mac2);
    CHECK(h.call(GD_CUSTOM_getConfig, {}, "") == E_OK);
    CHECK(h.dt.sentByte(29) == 0);

    // 0xff forgets it
    h.td->setMac(mac);
    CHECK(h.call(GD_CUSTOM_setBootDrive, {}, "", 0xff) == E_OK);
    CHECK(h.call(GD_CUSTOM_getConfig, {}, "") == E_OK);
    CHECK(h.dt.sentByte(29) == 0);
}

//---------------------------------------------------------------------------------------------------------------------
// TOS quirks copied on purpose (intentional, to reproduce TOS behavior), odd chars, handles of one file

static uint8_t fwriteData(TranslatedDiskHarness& h, uint8_t handle, const std::string& data)
{
    h.dt.fromSt.assign(data.begin(), data.end());
    uint8_t cmd[ACSI_CMD_SIZE] = {0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GEMDOS_Fwrite, handle,
                                  (uint8_t) (data.size() >> 16), (uint8_t) (data.size() >> 8), (uint8_t) data.size()};
    h.dt.lastStatus = 0xff;
    h.td->processCommand(cmd);
    return h.dt.lastStatus;
}

static std::string hostContent(TranslatedDiskHarness& h, const std::string& name)
{
    std::string out;
    FILE *f = fopen(h.host(name).c_str(), "rb");
    REQUIRE(f != NULL);
    int c;
    while((c = fgetc(f)) != EOF) {
        out += (char) c;
    }
    fclose(f);
    return out;
}

TEST_CASE("translated disk: Fwrite through a handle opened for reading works, like on TOS (intentional)")
{
    TranslatedDiskHarness h;
    FILE *f = fopen(h.host("DATA.TXT").c_str(), "w");
    fputs("1234", f);
    fclose(f);

    uint8_t handle = h.call(GEMDOS_Fopen, {0}, "D:\\DATA.TXT");
    REQUIRE(handle < 0x80);
    CHECK(fwriteData(h, handle, "WXYZ") == RW_ALL_TRANSFERED);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(hostContent(h, "DATA.TXT") == "WXYZ");

    h.touch("RDONLY", 0444);                                    // read only file: still opened for reading only
    handle = h.call(GEMDOS_Fopen, {0}, "D:\\RDONLY");
    CHECK(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);
}

TEST_CASE("translated disk: writing doesn't change the file date, the Fdatime date stays, like on TOS 1.04 - 3.06 (intentional)")
{
    TranslatedDiskHarness h;
    h.touch("OLD.TXT");
    utimbuf ut = {946724400, 946724400};                        // 2000-01-01
    REQUIRE(utime(h.host("OLD.TXT").c_str(), &ut) == 0);

    uint8_t handle = h.call(GEMDOS_Fopen, {2}, "D:\\OLD.TXT");
    REQUIRE(handle < 0x80);
    CHECK(fwriteData(h, handle, "data") == RW_ALL_TRANSFERED);
    h.call(GEMDOS_Fclose, {}, "", handle);

    struct stat st;
    REQUIRE(stat(h.host("OLD.TXT").c_str(), &st) == 0);
    CHECK(st.st_mtime == 946724400);
    CHECK(hostContent(h, "OLD.TXT") == "data");
}

// Fdatime() through the ACSI command - date / time are in the command bytes 6 - 9
static uint8_t fdatime(TranslatedDiskHarness& h, uint8_t handle, bool set, uint16_t& atariTime, uint16_t& atariDate)
{
    uint8_t cmd[ACSI_CMD_SIZE] = {0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, GEMDOS_Fdatime, (uint8_t) (handle | (set ? 0x80 : 0)),
                                  (uint8_t) (atariTime >> 8), (uint8_t) atariTime, (uint8_t) (atariDate >> 8), (uint8_t) atariDate};
    h.dt.lastStatus = 0xff;
    h.td->processCommand(cmd);
    if(!set) {
        atariTime = (h.dt.sentByte(0) << 8) | h.dt.sentByte(1);
        atariDate = (h.dt.sentByte(2) << 8) | h.dt.sentByte(3);
    }
    return h.dt.lastStatus;
}

static bool foundDateTime(TranslatedDiskHarness& h, const std::string& name, uint16_t& atariTime, uint16_t& atariDate)
{
    SearchParams sp;
    sp.path = h.drive + "/" + name;
    sp.attribs = 0x37;
    sp.addUpDir = false;
    sp.internal = NULL;
    DiskItem di;
    if(!ldp_findFirstAndNext(sp, di)) {
        return false;
    }
    atariTime = di.rawDateTime ? di.atariTime : Utils::fileTimeToAtariTime(&di.datetime);
    atariDate = di.rawDateTime ? di.atariDate : Utils::fileTimeToAtariDate(&di.datetime);
    return true;
}

TEST_CASE("translated disk: Fdatime with an invalid date / time keeps it as it is, like TOS")
{
    TranslatedDiskHarness h;
    uint8_t handle = h.call(GEMDOS_Fcreate, {0}, "D:\\DT.TXT");
    REQUIRE(handle < 0x80);

    uint16_t t = 0xffff, d = 0xffff;                            // hour 31, minute 63, month 15
    CHECK(fdatime(h, handle, true, t, d) == E_OK);
    t = d = 0;
    CHECK(fdatime(h, handle, false, t, d) == E_OK);
    CHECK(t == 0xffff);
    CHECK(d == 0xffff);
    h.call(GEMDOS_Fclose, {}, "", handle);

    CHECK(foundDateTime(h, "DT.TXT", t, d));                    // Fsfirst DTA too
    CHECK(t == 0xffff);
    CHECK(d == 0xffff);

    handle = h.call(GEMDOS_Fopen, {0}, "D:\\DT.TXT");
    REQUIRE(handle < 0x80);
    t = 0x6000; d = 0x5a21;                                     // a valid one (12:00:00, 2025-01-01) - no raw one any more
    CHECK(fdatime(h, handle, true, t, d) == E_OK);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(foundDateTime(h, "DT.TXT", t, d));
    CHECK(t == 0x6000);
    CHECK(d == 0x5a21);

    handle = h.call(GEMDOS_Fopen, {0}, "D:\\DT.TXT");         // invalid again, then the file changes on the host
    t = d = 0xffff;
    CHECK(fdatime(h, handle, true, t, d) == E_OK);
    h.call(GEMDOS_Fclose, {}, "", handle);
    utimbuf ut = {946724400, 946724400};
    REQUIRE(utime(h.host("DT.TXT").c_str(), &ut) == 0);
    CHECK(foundDateTime(h, "DT.TXT", t, d));
    CHECK(d != 0xffff);                                         // stale - the host date wins
}

TEST_CASE("translated disk: on TOS 4 writing updates the file date, like TOS 4.04")
{
    TranslatedDiskHarness h;
    h.hwConfig.tosVersion = 0x404;
    h.touch("OLD.TXT");
    utimbuf ut = {946724400, 946724400};                        // 2000-01-01
    REQUIRE(utime(h.host("OLD.TXT").c_str(), &ut) == 0);

    uint8_t handle = h.call(GEMDOS_Fopen, {2}, "D:\\OLD.TXT");
    REQUIRE(handle < 0x80);
    CHECK(fwriteData(h, handle, "data") == RW_ALL_TRANSFERED);
    h.call(GEMDOS_Fclose, {}, "", handle);

    struct stat st;
    REQUIRE(stat(h.host("OLD.TXT").c_str(), &st) == 0);
    CHECK(st.st_mtime > 946724400);                             // now, not 2000-01-01
}

TEST_CASE("translated disk: Fcreate with wildcards creates 'STAR????.TXT' on TOS 1.04 - 3.06 (intentional)")
{
    TranslatedDiskHarness h;

    uint8_t handle = h.call(GEMDOS_Fcreate, {0}, "D:\\STAR*.TXT");
    REQUIRE(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"STAR\xef\xbc\x9f\xef\xbc\x9f\xef\xbc\x9f\xef\xbc\x9f.TXT"}));  // '?' as U+FF1F
    CHECK(h.list() == std::vector<std::string>({"STAR????.TXT"}));

    handle = h.call(GEMDOS_Fcreate, {0}, "D:\\STAR????.TXT");  // the same file again - no second file
    REQUIRE(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(hostNames(h.drive).size() == 1);

    handle = h.call(GEMDOS_Fcreate, {0}, "D:\\Q?.TXT");
    REQUIRE(handle < 0x80);
    h.call(GEMDOS_Fclose, {}, "", handle);
    CHECK(h.call(GEMDOS_Fattrib, {0, 0}, "D:\\Q?.TXT") == FA_ARCHIVE);

    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\DI*\\A.TXT") == (uint8_t) EACCDN);   // wildcard in a folder name - no

    h.hwConfig.tosVersion = 0x404;                              // TOS 4 refuses it
    CHECK(h.call(GEMDOS_Fcreate, {0}, "D:\\NEW*.TXT") == (uint8_t) EBADRQ);
}

TEST_CASE("translated disk: Fdelete with a wildcard deletes the first match on TOS 1.04 - 3.06 (intentional), TOS 4 refuses")
{
    TranslatedDiskHarness h;
    h.touch("WILD1");
    usleep(20000);
    h.touch("WILD2");

    h.hwConfig.tosVersion = 0x404;
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\WILD*") == (uint8_t) EBADRQ);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"WILD1", "WILD2"}));

    h.hwConfig.tosVersion = 0x104;
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\WILD*") == E_OK);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"WILD2"}));    // the first (oldest) one, like TOS
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\WILD?") == E_OK);
    CHECK(hostNames(h.drive).empty());
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\WILD*") == (uint8_t) EFILNF);

    h.touch("NEWB");                                            // created first - first in a TOS dir, though not by name
    usleep(20000);
    h.touch("NEWA");
    CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\NEW*") == E_OK);
    CHECK(hostNames(h.drive) == std::vector<std::string>({"NEWA"}));
}

TEST_CASE("translated disk: Fdelete of an open file - its Fclose is EINTRN on TOS 1.04 - 3.06 (intentional), OK on TOS 4")
{
    TranslatedDiskHarness h;
    for(uint16_t tos : {0x104, 0x306, 0x404}) {
        h.hwConfig.tosVersion = tos;
        h.touch("OPEN.TXT");
        h.touch("OTHER.TXT");
        uint8_t handle = h.call(GEMDOS_Fopen, {0}, "D:\\OPEN.TXT");
        uint8_t other  = h.call(GEMDOS_Fopen, {0}, "D:\\OTHER.TXT");
        REQUIRE(handle < 0x80);
        REQUIRE(other < 0x80);

        CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\OPEN.TXT") == E_OK);
        CHECK(access(h.host("OPEN.TXT").c_str(), F_OK) != 0);
        CHECK(h.call(GEMDOS_Fclose, {}, "", handle) == (tos == 0x404 ? E_OK : (uint8_t) EINTRN));
        CHECK(h.call(GEMDOS_Fclose, {}, "", handle) == E_NOTHANDLED);    // closed anyway
        CHECK(h.call(GEMDOS_Fclose, {}, "", other) == E_OK);             // other files aren't touched
        CHECK(h.call(GEMDOS_Fdelete, {}, "D:\\OTHER.TXT") == E_OK);
    }
}

TEST_CASE("translated disk: Frename moves a folder to another folder only on TOS 4 - 1.04 - 3.06 rename it in place (intentional)")
{
    TranslatedDiskHarness h;
    REQUIRE(mkdir(h.host("DIR").c_str(), 0755) == 0);
    REQUIRE(mkdir(h.host("OTHER").c_str(), 0755) == 0);
    REQUIRE(mkdir(h.host("OTHER/SUB").c_str(), 0755) == 0);
    h.touch("DIR/IN.TXT");

    h.hwConfig.tosVersion = 0x206;
    CHECK(frename(h, "D:\\DIR", "D:\\OTHER\\DIR") == (uint8_t) EACCDN);
    CHECK(frename(h, "D:\\OTHER\\SUB", "D:\\SUB") == (uint8_t) EACCDN);           // not up either
    CHECK(frename(h, "D:\\OTHER\\SUB", "D:\\OTHER\\..\\SUB") == (uint8_t) EACCDN);
    CHECK(frename(h, "D:\\DIR", "D:\\DIR2") == E_OK);                             // in place - fine
    CHECK(frename(h, "D:\\OTHER\\SUB", "D:\\OTHER\\..\\OTHER\\SUB2") == E_OK); // the same folder, other path
    CHECK(frename(h, "D:\\DIR2\\IN.TXT", "D:\\OTHER\\IN.TXT") == E_OK);         // files still move

    h.hwConfig.tosVersion = 0x404;
    CHECK(frename(h, "D:\\DIR2", "D:\\OTHER\\DIR2") == E_OK);
    struct stat st;
    CHECK(stat(h.host("OTHER/DIR2").c_str(), &st) == 0);
}

TEST_CASE("translated disk: '+ , ; = [ ]' and Atari chars are kept in names, like on TOS")
{
    TranslatedDiskHarness h;

    const char* names[] = { "A+B,C;D", "[A]=B", "CAF\x82.TXT", "\x84\x94\x81.\x8e" };
    for(const char* n : names) {
        uint8_t handle = h.call(GEMDOS_Fcreate, {0}, std::string("D:\\") + n);
        REQUIRE(handle < 0x80);
        h.call(GEMDOS_Fclose, {}, "", handle);
    }

    std::vector<std::string> host = hostNames(h.drive);         // UTF-8 on the host
    CHECK(std::find(host.begin(), host.end(), "CAF\xc3\xa9.TXT") != host.end());
    CHECK(std::find(host.begin(), host.end(), "A+B,C;D") != host.end());

    std::vector<std::string> atari = h.list();                  // the same names back on the Atari
    for(const char* n : names) {
        CHECK(std::find(atari.begin(), atari.end(), n) != atari.end());
        uint8_t handle = h.call(GEMDOS_Fopen, {0}, std::string("D:\\") + n);
        CHECK(handle < 0x80);
        h.call(GEMDOS_Fclose, {}, "", handle);
    }
}

TEST_CASE("translated disk: GD_CUSTOM_getFileGroup - handles open on the same file")
{
    TranslatedDiskHarness h;
    h.touch("ONE");
    h.touch("TWO");

    uint8_t a = h.call(GEMDOS_Fopen, {2}, "D:\\ONE");
    uint8_t b = h.call(GEMDOS_Fopen, {2}, "D:\\TWO");
    uint8_t c = h.call(GEMDOS_Fopen, {2}, "D:\\one");          // the same as 'a'
    REQUIRE((a < 0x80 && b < 0x80 && c < 0x80));

    auto group = [&](uint8_t handle) {
        CHECK(h.call(GD_CUSTOM_getFileGroup, {}, "", handle) == E_OK);
        return h.dt.sentByte(0);
    };
    CHECK(group(a) == a);
    CHECK(group(b) == b);
    CHECK(group(c) == a);

    CHECK(fwriteData(h, a, "AB") == RW_ALL_TRANSFERED);        // host side: written data visible through the other handle
    CHECK(hostContent(h, "ONE") == "AB");

    CHECK(h.call(GD_CUSTOM_getFileGroup, {}, "", 39) == E_NOTHANDLED);
}
