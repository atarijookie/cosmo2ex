// Tests of GEMDOS file attributes on a non-FAT drive (FAT attributes need a vfat mount, not available here):
// FA_DIR, FA_READONLY from write permission, FA_HIDDEN from name starting with '.', hidden / system / archive in the
// extended attribute user.atari.attribs - without it files are archive (like new files on TOS 1.04+)

#include <sys/stat.h>
#include <map>

#include "test_helpers.h"

static mode_t modeOf(const std::string& path)
{
    struct stat st;
    REQUIRE(stat(path.c_str(), &st) == 0);
    return st.st_mode & 07777;
}

// name -> attributes of everything found for the search path
static std::map<std::string, uint8_t> findAll(const std::string& path)
{
    std::map<std::string, uint8_t> found;
    SearchParams sp;
    sp.path = path;
    sp.attribs = 0xff;
    sp.addUpDir = true;
    sp.internal = NULL;

    DiskItem di;
    while(ldp_findFirstAndNext(sp, di)) {
        found[di.name] = di.attribs;
    }
    return found;
}

TEST_CASE_FIXTURE(ScratchDir, "ldp_getAttributes - dir, read only from write permission, hidden from leading dot")
{
    sh("mkdir -p " + p("d/sub") + " " + p("d/.hiddendir"));
    sh("touch " + p("d/normal") + " " + p("d/readonly") + " " + p("d/.hidden"));
    sh("chmod 444 " + p("d/readonly"));

    uint8_t a;
    REQUIRE(ldp_getAttributes(p("d/normal"), a));       CHECK(a == FA_ARCHIVE);
    REQUIRE(ldp_getAttributes(p("d/readonly"), a));     CHECK(a == (FA_READONLY | FA_ARCHIVE));
    REQUIRE(ldp_getAttributes(p("d/.hidden"), a));      CHECK(a == (FA_HIDDEN | FA_ARCHIVE));
    REQUIRE(ldp_getAttributes(p("d/sub"), a));          CHECK(a == FA_DIR);
    REQUIRE(ldp_getAttributes(p("d/sub/"), a));         CHECK(a == FA_DIR);         // trailing separator
    REQUIRE(ldp_getAttributes(p("d/.hiddendir"), a));   CHECK(a == (FA_DIR | FA_HIDDEN));
    REQUIRE(ldp_getAttributes(p("d/sub/.."), a));       CHECK(a == FA_DIR);         // '..' is not hidden

    CHECK_FALSE(ldp_getAttributes(p("d/notthere"), a));
}

// can the scratch dir keep hidden / system / archive in the extended attribute? (not on every OS / filesystem, e.g.
// Cygwin without NTFS extended attributes, tmpfs on older Linux) - without it they read back as the default (archive)
static bool xattrsWork(const std::string& probe)
{
    sh("touch " + probe);
    uint8_t a = 0;
    bool ok = ldp_setAttributes(probe, FA_SYSTEM) && ldp_getAttributes(probe, a) && a == FA_SYSTEM;
    sh("rm -f " + probe);
    if(!ok) {
        MESSAGE("no extended attributes here - hidden / system / archive checked as not kept");
    }
    return ok;
}

TEST_CASE_FIXTURE(ScratchDir, "ldp_setAttributes - read only is write permission, the rest in the extended attribute")
{
    sh("mkdir -p " + p("d"));
    sh("touch " + p("d/f"));
    sh("chmod 664 " + p("d/f"));

    const bool xa = xattrsWork(p("d/probe"));
    const uint8_t fileDefault = FA_ARCHIVE;             // what a file without the xattr reads as

    REQUIRE(ldp_setAttributes(p("d/f"), FA_READONLY));
    CHECK(modeOf(p("d/f")) == 0444);                    // all write permissions removed

    uint8_t a;
    REQUIRE(ldp_getAttributes(p("d/f"), a));
    CHECK(a == (xa ? FA_READONLY : (FA_READONLY | fileDefault)));     // archive cleared too

    REQUIRE(ldp_setAttributes(p("d/f"), 0));
    CHECK(modeOf(p("d/f")) == 0644);                    // owner can write again
    REQUIRE(ldp_getAttributes(p("d/f"), a));
    CHECK(a == (xa ? 0 : fileDefault));

    REQUIRE(ldp_setAttributes(p("d/f"), FA_HIDDEN | FA_SYSTEM | FA_ARCHIVE));
    CHECK(modeOf(p("d/f")) == 0644);
    REQUIRE(ldp_getAttributes(p("d/f"), a));
    CHECK(a == (xa ? (FA_HIDDEN | FA_SYSTEM | FA_ARCHIVE) : fileDefault));

    REQUIRE(ldp_setAttributes(p("d/f"), FA_READONLY | FA_HIDDEN));    // xattr set before write permission goes
    REQUIRE(ldp_getAttributes(p("d/f"), a));
    CHECK(a == (xa ? (FA_READONLY | FA_HIDDEN) : (FA_READONLY | fileDefault)));

    REQUIRE(ldp_setAttributes(p("d/f"), FA_ARCHIVE));   // the default again
    REQUIRE(ldp_getAttributes(p("d/f"), a));
    CHECK(a == FA_ARCHIVE);
    CHECK(system(("getfattr -n user.atari.attribs " + p("d/f") + " >/dev/null 2>&1").c_str()) != 0);   // nothing left

    sh("mkdir -p " + p("d/dir"));
    REQUIRE(ldp_setAttributes(p("d/dir"), FA_DIR | FA_ARCHIVE));
    REQUIRE(ldp_getAttributes(p("d/dir"), a));
    CHECK(a == (xa ? (FA_DIR | FA_ARCHIVE) : FA_DIR));

    CHECK_FALSE(ldp_setAttributes(p("d/notthere"), FA_READONLY));
}

TEST_CASE_FIXTURE(ScratchDir, "ldp_findFirstAndNext reports the same attributes as ldp_getAttributes")
{
    sh("mkdir -p " + p("d/SUB") + " " + p("d/.HDIR"));
    sh("touch " + p("d/NORMAL") + " " + p("d/RDONLY") + " " + p("d/.HFILE"));
    sh("chmod 444 " + p("d/RDONLY"));

    std::map<std::string, uint8_t> found = findAll(p("d/*.*"));

    CHECK(found["NORMAL"]   == FA_ARCHIVE);
    CHECK(found["RDONLY"]   == (FA_READONLY | FA_ARCHIVE));
    CHECK(found["SUB"]      == FA_DIR);
    CHECK(found["."]        == FA_DIR);                 // up-dirs are not hidden (used to be)
    CHECK(found[".."]       == FA_DIR);
    CHECK((found.size() == 7));                         // + the 2 hidden items, under their short names

    for(auto &f : found) {
        if(f.first[0] == '.' && f.first != "." && f.first != "..") {
            CAPTURE(f.first);
            CHECK((f.second & FA_HIDDEN) != 0);
        }
    }
}

TEST_CASE_FIXTURE(ScratchDir, "ldp_findFirstAndNext - attributes of entries not matching the pattern don't leak into the next match")
{
    sh("mkdir -p " + p("d"));
    sh("touch " + p("d/GAME.PRG"));
    for(int i=0; i<20; i++) {                           // dir order is not known - with this many, some come before GAME.PRG
        sh("mkdir " + p("d/.hidden" + std::to_string(i)));
    }

    std::map<std::string, uint8_t> found = findAll(p("d/*.PRG"));

    REQUIRE(found.count("GAME.PRG") == 1);
    CHECK(found["GAME.PRG"] == FA_ARCHIVE);             // used to get FA_DIR | FA_HIDDEN of the skipped dirs
}
