// vim: shiftwidth=4 softtabstop=4 tabstop=4 expandtab
#include <libgen.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdarg.h>
#include <fcntl.h>
#if defined(__linux__) || defined(__APPLE__) || defined(__CYGWIN__)     // Cygwin: user.* names, kept as NTFS extended attributes
#include <sys/xattr.h>
#define HAVE_XATTR
#endif
#if defined(__linux__)
#include <sys/ioctl.h>
#include <linux/msdos_fs.h>     // FAT_IOCTL_GET_ATTRIBUTES, FAT_IOCTL_SET_ATTRIBUTES
#endif

#include "utilslib.h"
#include "libdospath.h"

int logLevelConsole = 0;   // disabled by default
int logLevelFile = 0;      // disabled by default
std::string logFilePath = "/tmp/libdospath.log";        // default log file

uint32_t UtilsLib::getCurrentMs(void)
{
    struct timespec tp;
    int res;

    res = clock_gettime(CLOCK_MONOTONIC, &tp);                  // get current time

    if(res != 0) {                                              // if failed, fail
        return 0;
    }

    uint32_t val = (tp.tv_sec * 1000) + (tp.tv_nsec / 1000000);    // convert to milli seconds
    return val;
}

// FAT attributes - only Linux has a way to get / set them (vfat ioctl)
enum { FAT_OK, FAT_NOT_FAT, FAT_ERROR };

// FAT attribute bits - fixed by the FAT format (ATTR_* in linux/msdos_fs.h), here for systems without that header
#define FAT_ATTR_RO         0x01
#define FAT_ATTR_HIDDEN     0x02
#define FAT_ATTR_SYS        0x04
#define FAT_ATTR_ARCH       0x20

// Not on FAT: hidden, system and archive are kept in an extended attribute (1 byte, the GEMDOS bits). Without it a file
// is 'archive' (TOS 1.04+ sets that on every new file), a dir has none of them, and a name starting with '.' is hidden
// (Mac / Unix convention). With it, its bits are all there is - so a '.NAME' created by the Atari isn't hidden, like on
// TOS. Where the filesystem has no extended attributes (or another OS), they just can't be stored.
#define ATARI_XATTR         "user.atari.attribs"
#define XATTR_BITS          (FA_HIDDEN | FA_SYSTEM | FA_ARCHIVE)

static bool xattrGet(const std::string &hostPath, uint8_t &bits)
{
#if defined(HAVE_XATTR)
    uint8_t v = 0;
#if defined(__APPLE__)
    ssize_t res = getxattr(hostPath.c_str(), ATARI_XATTR, &v, 1, 0, 0);
#else
    ssize_t res = getxattr(hostPath.c_str(), ATARI_XATTR, &v, 1);
#endif
    if(res == 1) {
        bits = v & XATTR_BITS;
        return true;
    }
#endif
    return false;
}

// name starts with '.' - hidden by the Mac / Unix convention ('.' and '..' are not hidden)
static bool isDotName(const std::string &hostPath)
{
    std::string path = hostPath;
    UtilsLib::removeTrailingSeparator(path);
    size_t sep = path.rfind(HOSTPATH_SEPAR_CHAR);
    std::string name = (sep == std::string::npos) ? path : path.substr(sep + 1);
    return name.length() > 1 && name[0] == '.' && name != "..";
}

static void xattrSet(const std::string &hostPath, uint8_t bits, bool isDir)
{
#if defined(HAVE_XATTR)
    uint8_t defaultBits = (isDir ? 0 : FA_ARCHIVE) | (isDotName(hostPath) ? FA_HIDDEN : 0);   // what no xattr means
    bits &= XATTR_BITS;

    if(bits == defaultBits) {                       // the default - no need to keep anything
#if defined(__APPLE__)
        removexattr(hostPath.c_str(), ATARI_XATTR, 0);
#else
        removexattr(hostPath.c_str(), ATARI_XATTR);
#endif
        return;
    }

#if defined(__APPLE__)
    setxattr(hostPath.c_str(), ATARI_XATTR, &bits, 1, 0, 0);
#else
    setxattr(hostPath.c_str(), ATARI_XATTR, &bits, 1, 0);
#endif
#else
    (void) hostPath; (void) bits; (void) isDir;
#endif
}

// Fdatime() can set any 16 bit date / time - TOS writes them to the dir entry as they are, also invalid ones (0xffff:
// month 15, hour 31) and gives them back. A host time can't hold those, so they are kept in an extended attribute with
// the host mtime they were set with: date (2 bytes), time (2), mtime (8), big endian. When the file is changed on the
// host (or written, with a new mtime), the attribute is stale and ignored.
#define ATARI_DATETIME_XATTR    "user.atari.datetime"

bool UtilsLib::rawDateTimeGet(const std::string &hostPath, time_t mtime, uint16_t &atariDate, uint16_t &atariTime)
{
#if defined(HAVE_XATTR)
    uint8_t v[12];
#if defined(__APPLE__)
    ssize_t res = getxattr(hostPath.c_str(), ATARI_DATETIME_XATTR, v, sizeof(v), 0, 0);
#else
    ssize_t res = getxattr(hostPath.c_str(), ATARI_DATETIME_XATTR, v, sizeof(v));
#endif
    if(res != (ssize_t) sizeof(v)) {
        return false;
    }

    uint64_t storedMtime = 0;
    for(int i=0; i<8; i++) {
        storedMtime = (storedMtime << 8) | v[4 + i];
    }

    if((int64_t) storedMtime != (int64_t) mtime) {          // changed since - stale
        return false;
    }

    atariDate = (v[0] << 8) | v[1];
    atariTime = (v[2] << 8) | v[3];
    return true;
#else
    (void) hostPath; (void) mtime; (void) atariDate; (void) atariTime;
    return false;
#endif
}

void UtilsLib::rawDateTimeSet(const std::string &hostPath, time_t mtime, uint16_t atariDate, uint16_t atariTime, bool keep)
{
#if defined(HAVE_XATTR)
    if(!keep) {
#if defined(__APPLE__)
        removexattr(hostPath.c_str(), ATARI_DATETIME_XATTR, 0);
#else
        removexattr(hostPath.c_str(), ATARI_DATETIME_XATTR);
#endif
        return;
    }

    uint8_t v[12];
    v[0] = atariDate >> 8;  v[1] = atariDate & 0xff;
    v[2] = atariTime >> 8;  v[3] = atariTime & 0xff;
    uint64_t m = (uint64_t) (int64_t) mtime;
    for(int i=7; i>=0; i--) {
        v[4 + i] = m & 0xff;
        m >>= 8;
    }

#if defined(__APPLE__)
    setxattr(hostPath.c_str(), ATARI_DATETIME_XATTR, v, sizeof(v), 0, 0);
#else
    setxattr(hostPath.c_str(), ATARI_DATETIME_XATTR, v, sizeof(v), 0);
#endif
#else
    (void) hostPath; (void) mtime; (void) atariDate; (void) atariTime; (void) keep;
#endif
}

static int fatAttributesGet(const std::string &hostPath, uint32_t &dosattrs)
{
#if defined(__linux__)
    int fd = open(hostPath.c_str(), O_RDONLY | O_NONBLOCK);     // O_RDONLY works for dirs too
    if(fd < 0) {
        return FAT_ERROR;
    }

    __u32 attrs = 0;
    int res = ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attrs);      // fails if the file is not on FAT
    close(fd);

    dosattrs = attrs;
    return (res == 0) ? FAT_OK : FAT_NOT_FAT;
#else
    return FAT_NOT_FAT;
#endif
}

static int fatAttributesSet(const std::string &hostPath, uint8_t attribs)
{
#if defined(__linux__)
    int fd = open(hostPath.c_str(), O_RDONLY | O_NONBLOCK);     // setting doesn't need write access to the fd
    if(fd < 0) {
        return FAT_ERROR;
    }

    __u32 attrs = 0;
    if(ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attrs) < 0) {       // not on FAT
        close(fd);
        return FAT_NOT_FAT;
    }

    // only these - the kernel takes care of ATTR_DIR, and ATTR_VOLUME on a file would turn it into a volume label
    attrs = 0;
    if(attribs & FA_READONLY)   attrs |= FAT_ATTR_RO;
    if(attribs & FA_HIDDEN)     attrs |= FAT_ATTR_HIDDEN;
    if(attribs & FA_SYSTEM)     attrs |= FAT_ATTR_SYS;
    if(attribs & FA_ARCHIVE)    attrs |= FAT_ATTR_ARCH;

    int res = ioctl(fd, FAT_IOCTL_SET_ATTRIBUTES, &attrs);
    int err = errno;
    close(fd);
    errno = err;
    return (res == 0) ? FAT_OK : FAT_ERROR;
#else
    return FAT_NOT_FAT;
#endif
}

uint8_t UtilsLib::hostAttributes(const std::string &hostPath, const struct stat &st, bool &tryFat)
{
    uint8_t attribs = 0;
    bool isDir = S_ISDIR(st.st_mode);

    if(isDir) {
        attribs |= FA_DIR;
    }

    if(!(st.st_mode & S_IWUSR)) {           // no write permission (on FAT the mode comes from its read only attribute)
        attribs |= FA_READONLY;
    }

    uint8_t dotHidden = isDotName(hostPath) ? FA_HIDDEN : 0;     // without the xattr - see ATARI_XATTR
    bool onFat = false;

    if(tryFat && (isDir || S_ISREG(st.st_mode))) {   // not on devices, FIFOs - open() could block or have side effects
        uint32_t dosattrs = 0;
        int res = fatAttributesGet(hostPath, dosattrs);

        if(res == FAT_OK) {
            onFat = true;
            attribs |= dotHidden;                   // FAT has no place to say 'not hidden' for a '.' name
            if(dosattrs & FAT_ATTR_RO)      attribs |= FA_READONLY;
            if(dosattrs & FAT_ATTR_HIDDEN)  attribs |= FA_HIDDEN;
            if(dosattrs & FAT_ATTR_SYS)     attribs |= FA_SYSTEM;
            if(dosattrs & FAT_ATTR_ARCH)    attribs |= FA_ARCHIVE;
        } else if(res == FAT_NOT_FAT) {
            tryFat = false;
        }
    }

    if(!onFat && (isDir || S_ISREG(st.st_mode))) {
        uint8_t bits;
        if(xattrGet(hostPath, bits)) {
            attribs |= bits;
        } else {
            attribs |= dotHidden | (isDir ? 0 : FA_ARCHIVE);
        }
    } else if(!onFat) {
        attribs |= dotHidden;
    }

    return attribs;
}

bool UtilsLib::setHostAttributes(const std::string &hostPath, uint8_t attribs)
{
    struct stat st;
    if(stat(hostPath.c_str(), &st) != 0) {
        return false;
    }

    if(S_ISDIR(st.st_mode) || S_ISREG(st.st_mode)) {
        int res = fatAttributesSet(hostPath, attribs);

        if(res == FAT_OK) {
            return true;
        }

        if(res == FAT_ERROR) {
            return false;
        }
    }

    // not on FAT: read only is the write permission, hidden / system / archive go to an extended attribute (if possible)
    mode_t mode    = st.st_mode & 07777;
    mode_t newMode = (attribs & FA_READONLY) ? (mode & ~(S_IWUSR | S_IWGRP | S_IWOTH)) : (mode | S_IWUSR);
    bool   isDir   = S_ISDIR(st.st_mode);
    bool   special = isDir || S_ISREG(st.st_mode);

    // user extended attributes need write permission - set them while the item is still / already writable
    if(special && !(newMode & S_IWUSR)) {
        xattrSet(hostPath, attribs, isDir);
    }

    if(newMode != mode && chmod(hostPath.c_str(), newMode) != 0) {
        return false;
    }

    if(special && (newMode & S_IWUSR)) {
        xattrSet(hostPath, attribs, isDir);
    }

    return true;
}

uint16_t UtilsLib::fileTimeToAtariDate(struct tm *ptm)
{
    uint16_t atariDate = 0;

    if(ptm == NULL) {
        return 0;
    }

    atariDate |= (ptm->tm_year - 80) << 9;            // year (tm_year is 'years since 1900', we want 'years since 1980', so the difference is -80
    atariDate |= (ptm->tm_mon  +  1) << 5;            // month
    atariDate |= (ptm->tm_mday     );                 // day

    return atariDate;
}

uint16_t UtilsLib::fileTimeToAtariTime(struct tm *ptm)
{
    uint16_t atariTime = 0;

    if(ptm == NULL) {
        return 0;
    }

    atariTime |= (ptm->tm_hour      ) << 11;        // hours
    atariTime |= (ptm->tm_min       ) << 5;         // minutes
    atariTime |= (ptm->tm_sec   / 2 );              // seconds

    return atariTime;
}

void UtilsLib::fileDateTimeToHostTime(uint16_t atariDate, uint16_t atariTime, struct tm *ptm)
{
    uint16_t year, month, day;
    uint16_t hours, minutes, seconds;

    year    = (atariDate >> 9)   + 1980; // 0-119 with 0=1980
    month   = (atariDate >> 5)   & 0x0f; // 1-12
    day     =  atariDate         & 0x1f; // 1-31

    hours   =  (atariTime >> 11) & 0x1f;    // 0-23
    minutes =  (atariTime >>  5) & 0x3f;    // 0-59
    seconds = ( atariTime        & 0x1f) * 2;   // in unit of two

    memset(ptm, 0, sizeof(struct tm));
    ptm->tm_year    = year - 1900;      // number of years since 1900.
    ptm->tm_mon     = month - 1;    // The number of months since January, in the range 0 to 11
    ptm->tm_mday    = day;      // The day of the month, in the range 1 to 31.

    ptm->tm_hour    = hours;    // The number of hours past midnight, in the range 0 to 23
    ptm->tm_min     = minutes;  // The number of minutes after the hour, in the range 0 to 59
    ptm->tm_sec     = seconds;  // The number of seconds after the minute, normally in the range 0 to 59,
                                //  but can be up to 60 to allow for leap seconds.
}

void UtilsLib::mergeHostPaths(std::string &dest, const std::string &tail)
{
    if(dest.empty()) {      // if the 1st part is empty, then result is just the 2nd part
        dest = tail;
        return;
    }

    if(tail.empty()) {      // if the 2nd part is empty, don't do anything
        return;
    }

    bool endsWithSepar      = (dest[dest.length() - 1] == HOSTPATH_SEPAR_CHAR);
    bool startsWithSepar    = (tail[0] == HOSTPATH_SEPAR_CHAR);

    if(!endsWithSepar && !startsWithSepar){     // both don't have separator char? add it between them
        dest = dest + HOSTPATH_SEPAR_STRING + tail;
        return;
    }

    if(endsWithSepar && startsWithSepar) {      // both have separator char? remove one
        dest[dest.length() - 1] = 0;
        dest = dest + tail;
        return;
    }

    // in this case one of them has separator, so just merge them together
    dest = dest + tail;
}

void UtilsLib::splitFilenameFromPath(const std::string &pathAndFile, std::string &path, std::string &file)
{
    splitToTwoByDelim(pathAndFile, path, file, HOSTPATH_SEPAR_CHAR);
}

void UtilsLib::splitFilenameFromExt(const std::string &filenameAndExt, std::string &filename, std::string &ext)
{
    splitToTwoByDelim(filenameAndExt, filename, ext, '.');
}

void UtilsLib::splitToTwoByDelim(const std::string &input, std::string &beforeDelim, std::string &afterDelim, char delim)
{
    size_t sepPos = input.rfind(delim);

    if(sepPos == std::string::npos) {                           // delimiter not found? everything belongs to beforeDelim
        beforeDelim = input;
        afterDelim.clear();
    } else {                                                    // delimiter found? split it to two parts
        beforeDelim = input.substr(0, sepPos);
        afterDelim = input.substr(sepPos + 1);
    }
}

void UtilsLib::splitString(const std::string &s, char delim, std::vector<std::string> &elems)
{
    std::stringstream ss;
    ss.str(s);
    std::string item;
    while (std::getline(ss, item, delim)) {
        if(item.empty()) {              // skip empty items, e.g. start of path
            continue;
        }

        elems.push_back(item);
    }
}

void UtilsLib::joinStrings(std::vector<std::string>& elems, std::string& output, int count)
{
    // join string using path delimiter, but only 'count' parts of the input
    // if count == -1, join all parts
    // if count >= 0, join only that many parts

    output = "";                    // start with empty string

    int len = elems.size();         // get count of parts we were supplied with

    if(count >= 0 && count < len) { // if count is positive number and it's less than all the parts count, use it
        len = count;
    }

    if(count == 0) {                // if should join 0 elements, return root path only
        output = "/";
        return;
    }

    for(int i=0; i<len; i++) {      // join all or just requested count of parts
        output.append("/");         // append delimiter and element
        output.append(elems[i]);
    }
}

const char *UtilsLib::getExtension(const char *fileName)
{
    const char *pExt;
    pExt = strrchr(fileName, '.');  // find last '.'

    if(pExt == NULL) {              // last '.' not found? skip it
        return NULL;
    }

    pExt++;                         // move beyond '.'
    return pExt;
}

// Does dirPath contain an item with exactly this name? On a case-insensitive filesystem (APFS / HFS+ on macOS, FAT,
// NTFS) access() finds also the same name in other case, e.g. 'GAME.PRG' for 'Game.prg' - then the dir is searched
// for the exact name.
bool UtilsLib::existsWithExactName(const std::string &dirPath, const std::string &name)
{
    std::string fullPath = dirPath;
    mergeHostPaths(fullPath, name);

    if(access(fullPath.c_str(), F_OK) != 0) {       // doesn't exist in any case? (the usual answer, e.g. for new files)
        return false;
    }

    DIR *dir = opendir(dirPath.empty() ? "/" : dirPath.c_str());
    if(dir == NULL) {
        return false;
    }

    bool found = false;
    struct dirent *de;
    while((de = readdir(dir)) != NULL) {
        if(name == de->d_name) {
            found = true;
            break;
        }
    }

    closedir(dir);
    return found;
}

void UtilsLib::out(int logLevel, const char *format, ...)
{
    // NOTE: va_list is consumed by each vprintf() / vfprintf(), so every output gets its own copy of the args
    va_list args, argsCopy;
    va_start(args, format);

    // log to console
    if(logLevel <= logLevelConsole) {   // log level equal or below allowed console value? log to console
        va_copy(argsCopy, args);
        vprintf(format, argsCopy);
        va_end(argsCopy);
        printf("\n");
    }

    // log to file
    if(logLevel <= logLevelFile) {      // log level equal or below allowed file value? log to file
        logRotateIfNeeded();

        FILE *f = fopen(logFilePath.c_str(), "a+");        // try to open the file

        va_copy(argsCopy, args);
        if(f) {                         // file opened? write to file
            vfprintf(f, format, argsCopy);
            fprintf(f, "\n");
            fclose(f);
        } else {                        // failed to open the file? write to console
            vprintf(format, argsCopy);
            printf("\n");
        }
        va_end(argsCopy);
    }

    va_end(args);
}

void UtilsLib::logRotateIfNeeded(void)
{
    struct stat attr;
    int res = stat(logFilePath.c_str(), &attr);                 // get file stat

    if(res == 0 && (attr.st_size >= (1024*1024))) {             // file too big?
        std::string logFilePathOld = logFilePath + ".1";        // construct old log filename
        printf("will rotate log file: %s -> %s\n", logFilePath.c_str(), logFilePathOld.c_str());
        unlink(logFilePathOld.c_str());                         // if some previous old file exist, remove it
        rename(logFilePath.c_str(), logFilePathOld.c_str());            // rename current to old
    }
}

void UtilsLib::toHostSeparators(std::string &path)
{
    int len = path.length();

    for(int i=0; i<len; i++) {
        if(path[i] == '\\') {
            path[i] = '/';
        }
    }
}

void UtilsLib::removeTrailingSeparator(std::string& path)
{
    int len = path.length();

    if(len > 1 && path[len - 1] == HOSTPATH_SEPAR_CHAR) {    // path ending with '/'? remove it
        path.pop_back();
    }
}
