#include <iostream>
#include <map>
#include <stdint.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <assert.h>

#include "dirtranslator.h"
#include "utilslib.h"

#include "libdospath.h"
#include "transliterate.h"

DirTranslator* dt = NULL;
extern int logLevelConsole;
extern int logLevelFile;
extern std::string logFilePath;
extern int MAX_NAMES_IN_TRANSLATOR;

/*
    Call this function to set other than default value to some lib param

    paramNo     meaning                         paramVal
    0           set log level to console        0-4, 0 means logs off, 4 means debug logs
    1           set log level to file           0-4, 0 means logs off, 4 means debug logs
    2           set log file path               pointer to file path
    3           maximum names stored in ram     0-max_int_value
*/
extern "C" void ldp_setParam(int paramNo, uint64_t paramVal)
{
    switch(paramNo) {
        case 0:     logLevelConsole = (int) paramVal; break;
        case 1:     logLevelFile = (int) paramVal; break;
        case 2:     logFilePath = (char*) paramVal; break;
        case 3:     MAX_NAMES_IN_TRANSLATOR = (int) paramVal; break;
    }

    // calling of ldp_setParam() will always output to console and file
    if(paramNo == 2) {      // for cases when paramVal is a string
        UtilsLib::out(-1, "ldp_setParam - paramNo: %d, paramVal: %s (0x%08x)", paramNo, (char*) paramVal, (int) paramVal);
    } else {                // for cases when paramVal is an integer
        UtilsLib::out(-1, "ldp_setParam - paramNo: %d, paramVal: %d", paramNo, (int) paramVal);
    }
}

/*
    functions which use short file names (e.g. fopen()) will call this function
    with short file name and the function will convert if to long file name, which
    then can be used by host OS file functions to access the file

    :param shortPath: incoming short path
    :param longPath: outgoing long path

    :param refreshOnMiss: If true, then dict-miss (cache-miss) of short filename will trigger refresh of that dir translator.
                          (use true if filename should exist - e.g. on open(), delete())

                          If false, then dict-miss (cache-miss) of short filename will not try to do refresh of dir translator.
                          (use false if filename probably doesn't exist - e.g. on fcreate(), mkdir())
*/
extern "C" void ldp_shortToLongPath(const std::string &shortPath, std::string &longPath, bool refreshOnMiss, std::vector<std::string>* pSymlinksApplied)
{
    if(!dt) {
        dt = new DirTranslator();
    }

    UtilsLib::out(LDP_LOG_DEBUG, " ");      // this is just a visual divider in logs
    UtilsLib::out(LDP_LOG_DEBUG, "ldp_shortToLongPath - shortPath: %s", shortPath.c_str());
    dt->shortToLongPath(shortPath, longPath, refreshOnMiss, pSymlinksApplied, 0);
}

/*
    This function will rename / update single file name in the filename shortener. Call this when you rename a file from old to new name.
    :param hostPath: path where the updated file is located
    :param oldFileName: original filename from which we rename the file
    :param newFileName: new file name to which we rename the file
*/

extern "C" void ldp_updateFileName(const std::string& hostPath, const std::string& oldFileName, const std::string& newFileName)
{
    if(!dt) {
        dt = new DirTranslator();
    }

    dt->updateFileName(hostPath, oldFileName, newFileName);
}

/*
    Atari (ST charset) file name -> name to store on the host: Atari chars as UTF-8 (or U+F700 + char), and with
    convertQuestionMark also '?' as U+FF1F (TOS Fcreate() creates names with '?'). The Atari sees the same name back.
*/
extern "C" void ldp_atariNameToHost(const std::string& atariName, std::string& hostName, bool convertQuestionMark)
{
    atariNameToHost(atariName, hostName, convertQuestionMark);
}

/*
    Call this function to find all the files and dirs in the specified path.

    :param sp: all the search params you set before the first call, and then you keep all the values here without modifying them. 
                sp.internal - pointer to internal struct (SearchParamsInternal*) - set to NULL before 1st call, don't touch on subsequent calls
                sp.path     - path where we should look for files, can contain wildcards (*, ?) or even name matching single file
                sp.attribs  - file attributes we should look for, e.g. FA_DIR for directories, or jus 0xff for any kind of dir content
                sp.addUpDir - when set to true, then '.' and '..' folders will be reported back, otherwise they will be skipped
                sp.closeNow - if you need to terminate the file search before you reach the last file, set to true and call the findFirstAndNext() function

    :param di: the found disk item will be stored here (name, size, date and time)

    :return: true if any disk item was found, false if nothing more was found and the search can be terminated (no need to call findFirstAndNext() again, it will just return false)
*/
extern "C" bool ldp_findFirstAndNext(SearchParams& sp, DiskItem& di)
{
    if(!dt) {
        dt = new DirTranslator();
    }

    return dt->findFirstAndNext(sp, di);
}

/*
    This function will create a virtual symlink from source to destination, this means that:
        - if ldp_shortToLongPath() constructs a long path, which matches source, then it's replaced with destination,
          e.g. if you create a symlink - source: /this/is/source
                                         dest:   /tmp/something
          and the ldp_shortToLongPath() creates: /this/is/source/and/rest
          then instead of that it will return    /tmp/something/and/rest
        - the symlink is virtual, that means that after your app terminates, it doesn't leave any actual links on disk
          (= no need to clean up)
        - to remove this symlink, use the same source as when the symlink was created, but use empty destination value.

    :param longPathSource: if this is found in long path, it will be replaced with longPathDest
    :param longPathDest: this is what replaces the source path
*/
extern "C" void ldp_symlink(const std::string& longPathSource, const std::string& longPathDest)
{
    if(!dt) {
        dt = new DirTranslator();
    }

    dt->symlink(longPathSource, longPathDest);
}

/*
    Function returns true if symlink for the source is present.
    :param longPathSource: if this is present, will return true.
*/
extern "C" bool ldp_gotSymlink(const std::string& longPathSource)
{
    if(!dt) {
        dt = new DirTranslator();
    }

    return dt->gotSymlink(longPathSource);
}

/*
    Get GEMDOS attributes of host file or dir - the same as ldp_findFirstAndNext() reports for it:
        FA_DIR      - it's a directory
        FA_READONLY - owner has no write permission (on FAT the FAT read only attribute)
        FA_HIDDEN   - name starts with '.' (except '.' and '..'), on FAT also the FAT hidden attribute
        FA_SYSTEM   - only on FAT, the FAT system attribute (Linux only)

    :param hostPath: full host path to file or dir
    :param attribs: attributes are returned here
    :return: true on success, false if the file / dir doesn't exist (errno set)
*/
extern "C" bool ldp_getAttributes(const std::string& hostPath, uint8_t& attribs)
{
    struct stat st;
    if(stat(hostPath.c_str(), &st) != 0) {
        return false;
    }

    bool tryFat = true;
    attribs = UtilsLib::hostAttributes(hostPath, st, tryFat);
    return true;
}

/*
    Set GEMDOS attributes of host file or dir:
        FA_READONLY - removes / adds write permission, on FAT the FAT read only attribute
        FA_HIDDEN, FA_SYSTEM, FA_ARCHIVE - only on FAT (Linux only), elsewhere ignored
        FA_DIR, FA_VOLUME - ignored

    :param hostPath: full host path to file or dir
    :param attribs: new attributes
    :return: true on success (also when some attributes were ignored), false on failure (errno set)
*/
extern "C" bool ldp_setAttributes(const std::string& hostPath, uint8_t attribs)
{
    return UtilsLib::setHostAttributes(hostPath, attribs);
}

/*
    Raw GEMDOS date / time of a host file, which the host time can't hold (Fdatime() with an invalid date - TOS keeps it):
    ldp_setRawDateTime() keeps them (keep = true) or forgets them (keep = false) for the file with host mtime 'mtime',
    ldp_getRawDateTime() returns true and them while the file's mtime is still 'mtime'. ldp_findFirstAndNext() reports
    them in DiskItem::rawDateTime / atariDate / atariTime.
*/
extern "C" bool ldp_getRawDateTime(const std::string& hostPath, time_t mtime, uint16_t& atariDate, uint16_t& atariTime)
{
    return UtilsLib::rawDateTimeGet(hostPath, mtime, atariDate, atariTime);
}

extern "C" void ldp_setRawDateTime(const std::string& hostPath, time_t mtime, uint16_t atariDate, uint16_t atariTime, bool keep)
{
    UtilsLib::rawDateTimeSet(hostPath, mtime, atariDate, atariTime, keep);
}

/*
    You should call this function to release memory at the program exit.
*/
extern "C" void ldp_cleanup(void)
{
    if(dt) {
        delete dt;
        dt = NULL;
    }
}
