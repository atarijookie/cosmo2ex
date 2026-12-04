// vim: shiftwidth=4 softtabstop=4 tabstop=4 expandtab
#include <string>
#include <string.h>
#include <strings.h>
#include <stdio.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <algorithm>
#include <vector>
#include <sys/statvfs.h>
#include <dirent.h>
#include <errno.h>
#include <utime.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>

#include "../../misc/global.h"
#include "../../misc/debug.h"
#include "../../misc/utils.h"
#include "../../misc/settings.h"
#include "../acsidatatrans.h"
#include "translateddisk.h"
#include "translatedhelper.h"
#include "gemdos.h"
#include "gemdos_errno.h"
#include "../media/hosttools.h"

// read only for the ST: has the read only attribute (see ldp_getAttributes()) - checked also for root, who could write
// it anyway - or we just can't write it
static bool hostFileIsReadOnly(const std::string& hostPath)
{
    uint8_t attribs = 0;
    if(ldp_getAttributes(hostPath, attribs) && (attribs & FA_READONLY)) {
        return true;
    }

    return access(hostPath.c_str(), W_OK) != 0;
}

// the last name in a path from the ST - after the last '\' (and after 'X:'), e.g. '..' for 'A\..', '' for 'A\'
static std::string lastAtariName(const char *atariPath)
{
    std::string p = atariPath;
    if(p.size() >= 2 && p[1] == ':') {
        p = p.substr(2);
    }

    size_t sep = p.rfind('\\');
    return (sep == std::string::npos) ? p : p.substr(sep + 1);
}

void TranslatedDisk::onDsetdrv(uint8_t *cmd)
{
    // Dsetdrv() sets the current GEMDOS drive and returns a bitmap of mounted drives.

    int newDrive = cmd[5];

    if(newDrive > 15) {                             // drive number out of range? not handled
        logHdd(LOG_ERROR, "TranslatedDisk::onDsetdrv -- new drive index: %d (letter %c) -> out of range, FAIL", newDrive, newDrive + 'A');

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    if(newDrive < 2) {                              // floppy drive selected? store current drive, but don't handle
        currentDriveLetter  = 'A' + newDrive;       // store the current drive
        currentDriveIndex   = newDrive;
        saveClientState();

        logHdd(LOG_DEBUG, "TranslatedDisk::onDsetdrv -- new drive index: %d (letter %c) -> it's a floppy, not handled, current drive changed", newDrive, currentDriveLetter);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    if(conf[newDrive].enabled) {                    // if that drive is enabled in cosmosEx
        bool changed = false;
        if(currentDriveIndex != newDrive) {         // if the previous drive was different, mark that really changed
            changed = true;
        }

        currentDriveLetter  = 'A' + newDrive;       // store the current drive
        currentDriveIndex   = newDrive;
        saveClientState();

        uint16_t drives = getDrivesBitmap();
        dataTrans->addDataWord(drives);             // return the drives in data
        dataTrans->padDataToMul16();                // and pad to 16 bytes for DMA chip

        logHdd(LOG_DEBUG, "TranslatedDisk::onDsetdrv -- new drive index: %d (letter %c) -> is enabled, current drive: %s", newDrive, currentDriveLetter, (changed ? "really changed" : "was already it, not changed"));

        dataTrans->setStatus(E_OK);                 // return OK
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onDsetdrv -- new drive index: %d (letter %c) -> not handled", newDrive, newDrive + 'A');
    dataTrans->setStatus(E_NOTHANDLED);             // in other cases - not handled
}

void TranslatedDisk::onDgetdrv(uint8_t *cmd)
{
    // Dgetdrv() returns the current GEMDOS drive code. Drive A: is represented by
    // a return value of 0, B: by a return value of 1, and so on.

    if(conf[currentDriveIndex].enabled) {           // if we got this drive, return the current drive
        logHdd(LOG_DEBUG, "TranslatedDisk::onDgetdrv -- current drive is enabled");

        dataTrans->setStatus(currentDriveIndex);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onDgetdrv -- current drive not enabled, not handled");

    dataTrans->setStatus(E_NOTHANDLED);             // if we don't have this, not handled
}

void TranslatedDisk::onDsetpath(uint8_t *cmd)
{
    bool res;

    if(!conf[currentDriveIndex].enabled) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - current Drive Index - %d, not enabled, so not handled", currentDriveIndex);
        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onDsetpath - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    convertAtariASCIItoPc((char *) dataBuffer);     // try to fix the path with only allowed chars
    std::string newAtariPath = (char *) dataBuffer;

    // Like TOS, go through the path one name at a time - each must be an existing dir. Just simplifying the path first
    // (as for the other calls) accepted 'NOPE\..\DIR', a path to a file, and '..' above the root.
    std::string p = newAtariPath;
    pathSeparatorAtariToHost(p);
    cutNamesTo83(p);

    int atariDriveIndex = currentDriveIndex;
    if(p.size() >= 2 && p[1] == ':') {              // with drive letter - 'X:\DIR' absolute, 'X:DIR' relative to X:'s path
        atariDriveIndex = driveLetterToDriveIndex(p[0]);
        p = p.substr(2);

        if(atariDriveIndex == -1) {
            logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - %s - not our drive", newAtariPath.c_str());
            dataTrans->setStatus(E_NOTHANDLED);
            return;
        }
    }

    std::vector<std::string> parts;                 // the resulting dirs from root
    if(p.empty() || p[0] != '/') {                  // relative: start in the current path of that drive
        Utils::splitString(conf[atariDriveIndex].currentAtariPath, '/', parts);
        parts.erase(std::remove(parts.begin(), parts.end(), std::string("")), parts.end());    // from the leading '/'
    }

    std::vector<std::string> newParts;
    Utils::splitString(p, '/', newParts);

    for(size_t i=0; i<newParts.size(); i++) {
        std::string name = newParts[i];

        if(name.empty() || name == ".") {           // 'A\\B' or 'A\' or '.'
            continue;
        }

        if(name == "..") {
            if(parts.empty() && isTos4()) {         // TOS 4 stays in the root
                continue;
            }

            if(parts.empty()) {                     // above the root
                logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - %s - '..' above the root", newAtariPath.c_str());
                dataTrans->setStatus(EPTHNF);
                return;
            }
            parts.pop_back();
            continue;
        }

        Utils::toUpperCaseString(name);             // TOS stores the names as they are on disk - upper case
        parts.push_back(name);

        std::string atariPath, hostPath;
        for(size_t j=0; j<parts.size(); j++) {
            atariPath += HOSTPATH_SEPAR_STRING + parts[j];
        }
        createFullHostPath(atariPath, atariDriveIndex, hostPath);

        if(!hostDirExists(hostPath)) {
            logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - %s - %s isn't an existing dir", newAtariPath.c_str(), hostPath.c_str());
            struct stat stFile;
            bool isFile = stat(hostPath.c_str(), &stFile) == 0 && !S_ISDIR(stFile.st_mode);
            dataTrans->setStatus((isFile && isTos4()) ? EACCDN : EPTHNF);   // path not found - also for a file, but not on TOS 4
            return;
        }
    }

    std::string fullAtariPath;
    for(size_t j=0; j<parts.size(); j++) {
        fullAtariPath += HOSTPATH_SEPAR_STRING + parts[j];
    }

    if(currentDriveIndex != atariDriveIndex) {      // if we need to change the drive too
        currentDriveIndex   = atariDriveIndex;      // update the current drive index
        currentDriveLetter  = atariDriveIndex + 'A';

        logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - current drive changed to %c", currentDriveLetter);
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onDsetpath - newAtariPath: %s, fullAtariPath: %s - success", newAtariPath.c_str(), fullAtariPath.c_str());

    conf[currentDriveIndex].currentAtariPath = fullAtariPath;
    saveClientState();
    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onDgetpath(uint8_t *cmd)
{
    // Note! whichDrive 0 is the default drive, so drive numbers are +1
    int whichDrive = cmd[5];

    if(whichDrive == 0) {                           // current drive?
        whichDrive = currentDriveIndex;
    } else {                                        // the specified drive?
        whichDrive--;
    }

    if(whichDrive < 0 || whichDrive >= MAX_DRIVES || !conf[whichDrive].enabled) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onDgetpath - which drive: %d - not enabled!", whichDrive);

        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    std::string aPath = conf[whichDrive].currentAtariPath;
    pathSeparatorHostToAtari(aPath);

    logHdd(LOG_DEBUG, "TranslatedDisk::onDgetpath - which drive: %d, atari path: %s", whichDrive, aPath.c_str());

    // return the current path for current drive
    dataTrans->addDataCString(aPath.c_str(), true); // add terminating zero, just in case
    dataTrans->setStatus(E_OK);
}

bool TranslatedDisk::buildGemdosFindstorageData(TFindStorage& fs, const std::string& hostSearchString, uint8_t findAttribs, bool isRootDir, bool isInArchive, bool hideMissingTools)
{
    fs.clear();                     // clear find storage

    SearchParams sp;
    DiskItem di;

    // fill the search params with correct values
    sp.internal = NULL;                     // set internal to null before 1st call
    sp.path = hostSearchString;             // path to directory + some file matching pattern (*.* or exact filename or something similar)
    sp.attribs = findAttribs;               // search only for items with these attributes
    sp.addUpDir = !isRootDir;               // will add '.' and '..' if this is NOT root dir

    // go through the dir, find all items, store them in buffer
    uint8_t* bfr = fs.buffer;
    while(ldp_findFirstAndNext(sp, di)) {   // try to find item
        if(hideMissingTools && HostTools::hideOnConfigDrive(di.name)) {    // e.g. CE_BROWS.PRG without Chrome on the host
            continue;
        }
        if(!tosAttribsMatch(di.attribs, findAttribs)) {     // e.g. a dir found by its exact name, but FA_DIR not asked for
            continue;
        }
        if(fs.count < fs.maxCount) {        // if still can fit in the buffer
            diskItemToAtariFindStorageItem(di, bfr, isInArchive);   // disk item to this buffer position
            bfr += 23;                      // pointer in buffer to next item
            fs.count++;                     // count increment
        }
    }

    return true;    // when should we return false? even empty dir might be a valid result
}

void TranslatedDisk::diskItemToAtariFindStorageItem(DiskItem& di, uint8_t* buf, bool isInArchive)
{
    uint16_t atariTime = di.rawDateTime ? di.atariTime : Utils::fileTimeToAtariTime(&di.datetime);   // raw: invalid one
    uint16_t atariDate = di.rawDateTime ? di.atariDate : Utils::fileTimeToAtariDate(&di.datetime);   // set by Fdatime

    // GEMDOS File Attributes
    buf[0] = di.attribs;

    // GEMDOS Time
    buf[1] = atariTime >> 8;
    buf[2] = atariTime &  0xff;

    // GEMDOS Date
    buf[3] = atariDate >> 8;
    buf[4] = atariDate &  0xff;

    // file size with respect to GEMDOS maximum file size
    uint32_t size = (di.size > GEMDOS_FILE_MAXSIZE) ? GEMDOS_FILE_MAXSIZE : di.size;
    buf[5] = (size >>  24) & 0xff;
    buf[6] = (size >>  16) & 0xff;
    buf[7] = (size >>   8) & 0xff;
    buf[8] =  size         & 0xff;

    // Filename -- d_fname[14]
    memset(&buf[9], 0, 14);                             // first clear the mem
    strncpy((char *) &buf[9], di.name.c_str(), 14);     // copy the filename - 'FILE.C'
}

void TranslatedDisk::onFsfirst(uint8_t *cmd)
{
    bool res;

    // initialize find storage in case anything goes bad
    tempFindStorage.clear();

    //----------
    // first get the params
    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    std::string atariSearchString, hostSearchString;

    uint32_t dta           = Utils::getDword(dataBuffer);  // bytes 0 to 3 contain address of DTA used on ST with this Fsfirst() - will be used as identifier for Fsfirst() / Fsnext()

    uint8_t findAttribs    = dataBuffer[4];                // get find attribs (dirs | hidden | ...)

    // TOS ignores spaces in the search mask (names are space-padded 8.3 internally), so apps like Signum
    // send e.g. "C:\SIGNUM3\*.SDK       " and expect it to match "*.SDK". Remove spaces from the
    // last path component before convertAtariASCIItoPc() would turn them into '_' and break the match.
    {
        char *s = (char *) (dataBuffer + 5);
        s[512 - 5 - 1] = 0;                             // make sure it's terminated within the buffer
        char *name = strrchr(s, '\\');
        name = name ? (name + 1) : s;
        char *dst = name;
        for(char *src = name; *src; src++) {
            if(*src != ' ') {
                *dst++ = *src;
            }
        }
        *dst = 0;
    }

    convertAtariASCIItoPc((char *) (dataBuffer + 5));   // try to fix the path with only allowed chars
    atariSearchString   = (char *) (dataBuffer + 5);    // get search string, e.g.: C:\\*.*

    logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst(%08x) - atari search string: %s, find attribs: 0x%02x", dta, atariSearchString.c_str(), findAttribs);

    if(LOG_DEBUG <= logLevel) {                   // only when debug is enabled
        std::string atts;
        atariFindAttribsToString(findAttribs, atts);
        logHdd(LOG_DEBUG, "find attribs: 0x%02x -> %s", findAttribs, atts.c_str());
    }

    bool waitingForMount, isInArchive = false;       // never set by createFullAtariPathAndFullHostPath() now (no archive mounting)
    int  atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(atariSearchString, fullAtariPath, atariDriveIndex, hostSearchString, waitingForMount, &isInArchive);

    if(!res) {                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onFsfirst - atari search string: %s -- failed to create host path", atariSearchString.c_str());

        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - atari search string: %s, host search string: %s", atariSearchString.c_str(), hostSearchString.c_str());

    //----------
    // now get the dir translator for the right drive
    // check if this is a root directory
    std::string justPath, justSearchString;
    Utils::splitFilenameFromPath(hostSearchString, justPath, justSearchString);

    bool rootDir = isRootDir(justPath);

    if(findAttribs == FA_VOLUME) {                                  // only the volume label: TOS has it only in the root
        if(!rootDir || isInArchive) {
            dataTrans->setStatus(EFILNF);
            return;
        }

        storeVolumeLabel(dta, atariDriveIndex);
        dataTrans->setStatus(E_OK);
        return;
    }

    if(!isInArchive && !hostDirExists(justPath)) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - dir %s doesn't exist", justPath.c_str());
        dataTrans->setStatus(EPTHNF);                               // like TOS: missing dir is 'path not found'
        return;
    }

    //now use the dir translator to get the dir content
    bool configDriveRoot = rootDir && atariDriveIndex == configDriveIndex;
    if(configDriveRoot) {
        HostTools::refresh();                                       // the answer counts for the next listing
    }
    res = buildGemdosFindstorageData(tempFindStorage, hostSearchString, findAttribs, rootDir, isInArchive, configDriveRoot);

    if(!res) {
        logHdd(LOG_ERROR, "TranslatedDisk::onFsfirst - host search string: %s -- failed to build gemdos find storage data", hostSearchString.c_str());

        dataTrans->setStatus(EFILNF);                               // file not found
        return;
    }

    if (tempFindStorage.count == 0) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - host search string: %s 0 entries found", hostSearchString.c_str());

        dataTrans->setStatus(EFILNF);                               // file not found
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - host search string: %s -- found %d dir entries", hostSearchString.c_str(), tempFindStorage.count);

    //----------
    // now copy from temp findStorage to the some findStorages arrays
    int index;

    index = getFindStorageIndexByDta(dta);                              // see if we already have that DTA

    if(index != -1) {                                                   // got the DTA, reuse it
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - DTA %08x is in findStorage, reusing...", dta);
    } else {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsfirst - DTA %08x not in findStorage, will try to find empty findStorage slot", dta);

        index = getEmptyFindStorageIndex();

        if(index == -1) {
            logHdd(LOG_ERROR, "TranslatedDisk::onFsfirst - failed to find empty storage slot!");
            dataTrans->setStatus(EFILNF);                               // file not found
            return;
        }
    }

    findStorages[index]->copyDataFromOther(&tempFindStorage);
    findStorages[index]->dta = dta;
    findStorages[index]->touch();
    //----------

    dataTrans->setStatus(E_OK);                                     // OK!
}

// Fsfirst(..., FA_VOLUME) in the root - there's no label on the host, make one up: 'CE_DRV_C' ('CE_CFG_O' on the config drive)
void TranslatedDisk::storeVolumeLabel(uint32_t dta, int atariDriveIndex)
{
    tempFindStorage.clear();

    DiskItem di;
    di.name = std::string(atariDriveIndex == configDriveIndex ? "CE_CFG_" : "CE_DRV_") + (char) ('A' + atariDriveIndex);
    di.attribs = FA_VOLUME;
    di.size = 0;
    time_t now = time(NULL);
    localtime_r(&now, &di.datetime);

    diskItemToAtariFindStorageItem(di, tempFindStorage.buffer, false);
    tempFindStorage.count = 1;

    int index = getFindStorageIndexByDta(dta);
    if(index == -1) {
        index = getEmptyFindStorageIndex();
    }

    if(index != -1) {
        findStorages[index]->copyDataFromOther(&tempFindStorage);
        findStorages[index]->dta = dta;
        findStorages[index]->touch();
    }
}

void TranslatedDisk::onFsnext(uint8_t *cmd)
{
    uint32_t dta       = Utils::getDword(cmd + 5);                 // bytes 5 to 8   contain address of DTA used on ST with Fsfirst() - will be used as identifier for Fsfirst() / Fsnext()
    int   dirIndex  = Utils::getWord(cmd + 9);                  // bytes 9 and 10 contain the index of the item from which we should start sending data to ST

    logHdd(LOG_DEBUG, "TranslatedDisk::onFsnext -- DTA: %08x, dirIndex: %d", dta, dirIndex);

    int index = getFindStorageIndexByDta(dta);                  // now see if we have findStorage for this DTA
    if(index == -1) {                                           // not found?
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsnext(%08x) - the findBuffer for this DTA not found!", dta);
        dataTrans->setStatus(ENMFIL);                           // no more files!
        return;
    }

    TFindStorage *fs = findStorages[index];                     // this is the findStorage with which we will work
    fs->touch();

    int byteCount   = 512 - 2;                                  // how many bytes we have on the transfered sectors? -2 because 1st uint16_t is count of DTAs transfered
    int dtaSpace    = byteCount / 23;                           // how many DTAs we can fit in there?

    int dtaRemaining = fs->count - dirIndex;                    // calculate how many we have until the end

    if(dtaRemaining <= 0) {                                     // nothing more to transfer (or dirIndex past the end)?
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsnext(%08x) - no more DTA remaining", dta);

        fs->lastUse = 0;                                        // finished - reused first, but kept: a copy of the DTA made in the middle of the search may still continue (TOS keeps the state in the DTA)
        dataTrans->setStatus(ENMFIL);                           // no more files!
        return;
    }

    int dtaToSend = (dtaRemaining < dtaSpace) ? dtaRemaining : dtaSpace;    // we can send max. dtaSpace count of DTAs

    logHdd(LOG_DEBUG, "TranslatedDisk::onFsnext(%08x) - sending %d DTAs to ST", dta, dtaToSend);

    dataTrans->addDataWord(dtaToSend);                          // first word: how many DTAs we're sending

    uint32_t addr  = dirIndex * 23;                                // calculate offset from which we will start sending stuff
    uint8_t *buf   = &fs->buffer[addr];                            // and get pointer to this location

    dataTrans->addDataBfr(buf, dtaToSend * 23, true);           // now add the data to buffer

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onFsnext_last(uint8_t *cmd)                   // after last Fsnext() call this to release the findStorage
{
    uint32_t dta = Utils::getDword(cmd + 5);                       // bytes 5 to 8 contain address of DTA used on ST with Fsfirst() - will be used as identifier for Fsfirst() / Fsnext()

    int index = getFindStorageIndexByDta(dta);                  // now see if we have findStorage for this DTA
    if(index == -1) {                                           // not found?
        logHdd(LOG_DEBUG, "TranslatedDisk::onFsnext_last(%08x) - the findBuffer for this DTA not found!", dta);
        dataTrans->setStatus(EIHNDL);                           // invalid handle
        return;
    }

    findStorages[index]->lastUse = 0;                           // finished - reused first, but kept (see onFsnext)
    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onDfree(uint8_t *cmd)
{
    int whichDrive = cmd[5];

    if(whichDrive == 0) {                           // current drive?
        whichDrive = currentDriveIndex;
    } else {                                        // the specified drive?
        whichDrive--;
    }

    if(whichDrive < 0 || whichDrive >= MAX_DRIVES || !conf[whichDrive].enabled) {
        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    uint32_t clustersTotal     = 0;
    uint32_t clustersFree      = 0;
    uint32_t sectorsPerCluster = 0;

    struct statvfs *svfs;
    svfs = (struct statvfs *) malloc( sizeof(struct statvfs) );

    std::string pathToAnyFile = conf[whichDrive].hostRootPath + "/.";       // create path to any file in that file system

    int res = statvfs(pathToAnyFile.c_str(), svfs);                         // get filesystem info

    if(res == 0) {
        unsigned long blksize, blocks, freeblks;
        blksize     = svfs->f_bsize;
        blocks      = svfs->f_blocks;
        freeblks    = svfs->f_bfree;

        clustersFree        = freeblks;             // store count of free blocks
        clustersTotal       = blocks;               // store count of all blocks
        sectorsPerCluster   = blksize / 512;        // store count of sectors per block (cluster)

        logHdd(LOG_DEBUG, "TranslatedDisk::onDfree - free: %lu, total: %lu, spc: %d", clustersFree, clustersTotal, (int) sectorsPerCluster);
    } else {
        logHdd(LOG_ERROR, "TranslatedDisk::onDfree - statvfs FAIL");
    }

    free(svfs);

    dataTrans->addDataDword(clustersFree);          // No. of Free Clusters
    dataTrans->addDataDword(clustersTotal);         // Clusters per Drive
    dataTrans->addDataDword(512);                   // Bytes per Sector
    dataTrans->addDataDword(sectorsPerCluster);     // Sectors per Cluster

    dataTrans->setStatus(E_OK);                     // everything OK
}

void TranslatedDisk::onDcreate(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    //---------------
    // find out if it's not ending with \ and thus having empty new dir name
    int len = strlen((char *) dataBuffer);

    if(isTos4() && (strcmp((char *) dataBuffer, "\\") == 0 || (len == 3 && dataBuffer[1] == ':' && dataBuffer[2] == '\\'))) {
        dataTrans->setStatus(E_OK);                         // TOS 4: Dcreate("\\") - the root exists, nothing to do, OK
        return;
    }

    if(len > 0) {                                           // there is some path specified?
        if(dataBuffer[len - 1] == ATARIPATH_SEPAR_CHAR) {   // if the path ends with \, then it's invalid (no new dir name specified), return PATH NOT FOUND
            dataTrans->setStatus(EPTHNF);
            return;
        }
    }

    std::string newName = lastAtariName((char *) dataBuffer);
    if(newName.empty() || newName == "." || newName == "..") {  // TOS: no name - path not found (it used to be EACCDN)
        dataTrans->setStatus(!isTos4() ? EPTHNF : (newName.empty() ? EBADRQ : EACCDN));
        return;
    }

    //---------------
    // if the new directory name contains ? or *, fail with EACCDN
    if(pathContainsWildCards((char *) dataBuffer)) {
        dataTrans->setStatus(isTos4() ? EBADRQ : EACCDN);
        return;
    }

    //---------------
    // create absolute host path from relative atari path
    std::string newAtariPath, hostPath;

    convertAtariASCIItoPc((char *) dataBuffer);     // try to fix the path with only allowed chars
    newAtariPath =        (char *) dataBuffer;

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(newAtariPath, fullAtariPath, atariDriveIndex, hostPath, waitingForMount);

    if(!res) {                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onDcreate - newAtariPath: %s -- createFullAtariPath failed", newAtariPath.c_str());

        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onDcreate -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    if(isReadOnlyDrive(atariDriveIndex)) {                // config drive - the ST must not change it
        logHdd(LOG_DEBUG, "TranslatedDisk::onDcreate - drive %c: is read only", 'A' + atariDriveIndex);
        dataTrans->setStatus(EACCDN);
        return;
    }

    //---------------
    // if the new dir already exists, return ACCESS DENIED
    bool newPathAlreadyExists = hostPathExists(hostPath, true);
    if(newPathAlreadyExists) {
        dataTrans->setStatus(EACCDN);
        return;
    }

    //---------------
    // check if the specified new path doesn't contain some path, which doesn't exist
    std::string path, file;
    Utils::splitFilenameFromPath(hostPath, path, file);

    bool subPathForNewDirExists = hostPathExists(path);
    if(!subPathForNewDirExists) {                   // if the path before the name of new dir doesn't exist, return PATH NOT FOUND
        dataTrans->setStatus(EPTHNF);
        return;
    }

    //---------------
    // now try to create the dir
    int status = mkdir(hostPath.c_str(), S_IRWXU | S_IRWXG | S_IROTH | S_IXOTH);        // mod: 0x775

    if(status == 0) {                               // directory created?
        logHdd(LOG_DEBUG, "TranslatedDisk::onDcreate - newAtariPath: %s -> hostPath: %s -- dir created", newAtariPath.c_str(), hostPath.c_str());

        if(lastAtariName(newAtariPath.c_str())[0] == '.') {       // '.NAME' from the Atari isn't hidden, like on TOS - the
            ldp_setAttributes(hostPath, 0);                         // xattr says so (without it a '.' name is hidden)
        }

        dataTrans->setStatus(E_OK);
        return;
    }

    status = errno;

    if(status == EEXIST || status == EACCES) {      // path already exists or other access problem?
        logHdd(LOG_ERROR, "TranslatedDisk::onDcreate - newAtariPath: %s -> hostPath: %s -- failed to create dir", newAtariPath.c_str(), hostPath.c_str());

        dataTrans->setStatus(EACCDN);
        return;
    }

    dataTrans->setStatus(EINTRN);                   // some other error
}

void TranslatedDisk::onDdelete(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    std::string newAtariPath, hostPath;

    convertAtariASCIItoPc((char *) dataBuffer);     // try to fix the path with only allowed chars
    newAtariPath =        (char *) dataBuffer;

    if(isTos4() && !newAtariPath.empty() && newAtariPath[newAtariPath.size() - 1] == '\\') {
        dataTrans->setStatus(EPTHNF);               // TOS 4: 'DIR\\' is not found (TOS 1.04 - 3.06 delete DIR)
        return;
    }

    if(lastAtariName(newAtariPath.c_str()) == "..") {   // would delete the parent of the current dir - TOS 4 refuses it too
        logHdd(LOG_DEBUG, "TranslatedDisk::onDdelete - %s - not deleting '..'", newAtariPath.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(newAtariPath, fullAtariPath, atariDriveIndex, hostPath, waitingForMount);

    if(!res) {                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onDdelete - newAtariPath: %s -- createFullAtariPath failed, the path doesn't bellong to us", newAtariPath.c_str());

        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onDdelete -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    if(isReadOnlyDrive(atariDriveIndex)) {                // config drive - the ST must not change it
        logHdd(LOG_DEBUG, "TranslatedDisk::onDdelete - drive %c: is read only", 'A' + atariDriveIndex);
        dataTrans->setStatus(EACCDN);
        return;
    }

    if(!hostDirExists(hostPath)) {                  // missing, or a file - TOS: path not found (it used to be EACCDN)
        logHdd(LOG_DEBUG, "TranslatedDisk::onDdelete - %s isn't an existing dir", hostPath.c_str());
        struct stat stFile;
        bool isFile = stat(hostPath.c_str(), &stFile) == 0;
        dataTrans->setStatus((isFile && isTos4()) ? EACCDN : EPTHNF);   // TOS 4: a file is 'access denied'
        return;
    }

    int ires = deleteDirectoryPlain(hostPath.c_str());

    logHdd(LOG_DEBUG, "TranslatedDisk::onDdelete - deleting directory hostPath: %s, result is %d", hostPath.c_str(), ires);

    dataTrans->setStatus(ires);
}

void TranslatedDisk::onFrename(uint8_t *cmd)
{
    bool res, res2;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    std::string oldAtariName, newAtariName;

    convertAtariASCIItoPc((char *) dataBuffer);                                 // try to fix the path with only allowed chars
    oldAtariName =        (char *) dataBuffer;                                  // get old name

    convertAtariASCIItoPc((char *) (dataBuffer + oldAtariName.length() + 1));   // try to fix the path with only allowed chars
    newAtariName =        (char *) (dataBuffer + oldAtariName.length() + 1);    // get new name

    int         atariDriveIndexOld, atariDriveIndexNew;
    std::string fullAtariPathOld,   fullAtariPathNew;
    bool        wfm1, wfm2;
    std::string oldHostName, newHostName;
    res  = createFullAtariPathAndFullHostPath(oldAtariName, fullAtariPathOld, atariDriveIndexOld, oldHostName, wfm1);
    res2 = createFullAtariPathAndFullHostPath(newAtariName, fullAtariPathNew, atariDriveIndexNew, newHostName, wfm2);

    if(wfm1 || wfm2) {                                                  // if either path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFrename -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    if(!res || !res2) {                                             // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onFrename - failed to createFullAtariPath for %s or %s", oldAtariName.c_str(), newAtariName.c_str());

        dataTrans->setStatus(E_NOTHANDLED);                         // if we don't have this, not handled
        return;
    }

    if(isTos4() && pathContainsWildCards(lastAtariName(newAtariName.c_str()).c_str())) {
        dataTrans->setStatus(EBADRQ);                               // TOS 4 (1.04 - 3.06 rename to it)
        return;
    }

    if(isReadOnlyDrive(atariDriveIndexOld) || isReadOnlyDrive(atariDriveIndexNew)) {   // from / to config drive? it must not change
        logHdd(LOG_DEBUG, "TranslatedDisk::onFrename - %s or %s is on read only drive", oldAtariName.c_str(), newAtariName.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFrename - rename %s to %s", oldHostName.c_str(), newHostName.c_str());

    if(!hostPathExists(oldHostName, true)) {                        // old path does not exist? fail, NOT FOUND
        dataTrans->setStatus(EFILNF);
        return;
    }

    struct stat stOld;
    if(stat(oldHostName.c_str(), &stOld) == 0 && !S_ISDIR(stOld.st_mode) && hostFileIsReadOnly(oldHostName)) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFrename - %s is read only", oldHostName.c_str());
        dataTrans->setStatus(EACCDN);                               // like TOS - a read only file can't be renamed
        return;
    }

    // TOS 1.04 - 3.06 rename a folder only in place - moving it into another folder is EACCDN (TOS 4 moves it).
    // Intentional, to reproduce TOS behavior.
    if(!isTos4() && stat(oldHostName.c_str(), &stOld) == 0 && S_ISDIR(stOld.st_mode)) {
        size_t sepOld = fullAtariPathOld.rfind('/');
        size_t sepNew = fullAtariPathNew.rfind('/');
        std::string parentOld = (sepOld == std::string::npos) ? "" : fullAtariPathOld.substr(0, sepOld);
        std::string parentNew = (sepNew == std::string::npos) ? "" : fullAtariPathNew.substr(0, sepNew);

        if(atariDriveIndexOld != atariDriveIndexNew || strcasecmp(parentOld.c_str(), parentNew.c_str()) != 0) {
            logHdd(LOG_DEBUG, "TranslatedDisk::onFrename - %s is a folder, TOS 1.04 - 3.06 don't move it to %s", oldHostName.c_str(), newHostName.c_str());
            dataTrans->setStatus(EACCDN);
            return;
        }
    }

    // TOS doesn't rename over an existing file / dir, but rename() would silently replace it. Unless it's the same item:
    // on a case-insensitive filesystem (APFS, FAT, NTFS) a new name differing only in case exists too - that's just
    // a change of case, and rename() does that.
    struct stat oldAttr, newAttr;
    if(lstat(newHostName.c_str(), &newAttr) == 0) {
        bool sameItem = lstat(oldHostName.c_str(), &oldAttr) == 0 && oldAttr.st_dev == newAttr.st_dev && oldAttr.st_ino == newAttr.st_ino;
        bool sameAtariName = atariDriveIndexOld == atariDriveIndexNew && strcasecmp(fullAtariPathOld.c_str(), fullAtariPathNew.c_str()) == 0;

        if(!sameItem || sameAtariName) {                            // TOS: renaming to its own name is EACCDN too
            logHdd(LOG_DEBUG, "TranslatedDisk::onFrename - %s already exists, not renaming %s", newHostName.c_str(), oldHostName.c_str());
            dataTrans->setStatus(EACCDN);
            return;
        }
    }

    int ires = rename(oldHostName.c_str(), newHostName.c_str());    // rename host file

    if(ires == 0) {                                                 // good
        dataTrans->setStatus(E_OK);
    } else {                                                        // error
        dataTrans->setStatus(EACCDN);
    }
}

void TranslatedDisk::onFdelete(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    std::string newAtariPath, hostPath;

    convertAtariASCIItoPc((char *) dataBuffer);     // try to fix the path with only allowed chars
    newAtariPath =        (char *) dataBuffer;

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(newAtariPath, fullAtariPath, atariDriveIndex, hostPath, waitingForMount);

    if(!res) {                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onFdelete - %s - createFullAtariPath failed", newAtariPath.c_str());

        dataTrans->setStatus(E_NOTHANDLED);         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFdelete  -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    if(isReadOnlyDrive(atariDriveIndex)) {                // config drive - the ST must not change it
        logHdd(LOG_DEBUG, "TranslatedDisk::onFdelete - drive %c: is read only", 'A' + atariDriveIndex);
        dataTrans->setStatus(EACCDN);
        return;
    }

    if(pathContainsWildCards(lastAtariName(newAtariPath.c_str()).c_str())) {
        if(isTos4()) {                              // TOS 4 refuses wildcards
            dataTrans->setStatus(EBADRQ);
            return;
        }

        // TOS 1.04 - 3.06 delete the first matching file only. Intentional, to reproduce TOS behavior.
        if(!findFirstMatchingFile(fullAtariPath, atariDriveIndex, hostPath)) {
            dataTrans->setStatus(EFILNF);
            return;
        }
    }

    //----------
    // File does not exist? fail, NOT FOUND
    if(!hostPathExists(hostPath, true)) {
        dataTrans->setStatus((isTos4() && !parentDirExists(hostPath)) ? EPTHNF : EFILNF);   // TOS 4: missing dir is EPTHNF
        return;
    }

    //----------
    // check if not trying to delete directory using Fdelete
    struct stat attr;
    res = stat(hostPath.c_str(), &attr);                            // get the file status

    if(res != 0) {
        logHdd(LOG_ERROR, "TranslatedDisk::onFdelete() -- stat(%s) failed", hostPath.c_str());
        dataTrans->setStatus(EINTRN);
        return;
    }

    bool isDir = (S_ISDIR(attr.st_mode) != 0);                      // check if it's a directory

    if(isDir) {                                                     // if it's a directory, return FILE NOT FOUND
        logHdd(LOG_ERROR, "TranslatedDisk::onFdelete() -- can't use Fdelete() to delete a directory!");
        dataTrans->setStatus(isTos4() ? EACCDN : EFILNF);
        return;
    }

    uint8_t attribs = 0;
    if(ldp_getAttributes(hostPath, attribs) && (attribs & FA_READONLY)) {  // read only file? TOS doesn't delete those
        logHdd(LOG_ERROR, "TranslatedDisk::onFdelete() -- %s is read only, not deleted", hostPath.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    //----------
    res = unlink(hostPath.c_str());

    if(res == 0) {                                  // file deleted?
        logHdd(LOG_DEBUG, "TranslatedDisk::onFdelete - %s - deleted, success", hostPath.c_str());

        if(!isTos4()) {                             // TOS 1.04 - 3.06: Fclose() of a handle to it will be EINTRN
            markOpenFilesDeleted(attr);
        }

        dataTrans->setStatus(E_OK);
        return;
    }

    logHdd(LOG_ERROR, "TranslatedDisk::onFdelete - %s - unlink failed", hostPath.c_str());

    int err = errno;

    if(err == ENOENT) {                             // file not found?
        dataTrans->setStatus(EFILNF);
        return;
    }

    if(err == EPERM || err == EACCES) {             // access denied?
        dataTrans->setStatus(EACCDN);
        return;
    }

    dataTrans->setStatus(EINTRN);                   // some other error
}

void TranslatedDisk::onFattrib(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    std::string atariName, hostName;

    bool setNotInquire  = dataBuffer[0];
    uint8_t attrAtariNew   = dataBuffer[1];

    convertAtariASCIItoPc((char *) (dataBuffer + 2));   // try to fix the path with only allowed chars
    atariName =           (char *) (dataBuffer + 2);    // get file name

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(atariName, fullAtariPath, atariDriveIndex, hostName, waitingForMount);

    if(!res) {                                                      // the path doesn't bellong to us?
        dataTrans->setStatus(E_NOTHANDLED);                         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFattrib -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    uint8_t oldAttrAtari = 0;
    if(!ldp_getAttributes(hostName, oldAttrAtari)) {                // missing (also in a missing dir): TOS 1.04+ EFILNF
        logHdd(LOG_DEBUG, "TranslatedDisk::onFattrib() -- %s : %s", hostName.c_str(), strerror(errno));
        dataTrans->setStatus((isTos4() && !parentDirExists(hostName)) ? EPTHNF : EFILNF);   // TOS 4: missing dir is EPTHNF
        return;
    }

    if(!setNotInquire) {                                            // GET: current attribs
        dataTrans->setStatus(oldAttrAtari);
        return;
    }

    if(isReadOnlyDrive(atariDriveIndex)) {                          // SET on config drive? it must not change
        logHdd(LOG_DEBUG, "TranslatedDisk::onFattrib - %s is on read only drive", hostName.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    // Folders work like on TOS 4 (TOS 1.x - 3.x return EFILNF for most of them - no use to copy that). Like TOS 1.04+:
    // a file can't become a dir or a volume label.
    bool isDir = (oldAttrAtari & FA_DIR) != 0;
    if((attrAtariNew & FA_VOLUME) || (!isDir && (attrAtariNew & FA_DIR))) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFattrib() -- %s - can't set attribs %02x", hostName.c_str(), attrAtariNew);
        dataTrans->setStatus(EACCDN);
        return;
    }

    attrAtariNew &= FA_READONLY | FA_HIDDEN | FA_SYSTEM | FA_ARCHIVE;
    if(isDir) {
        attrAtariNew |= FA_DIR;
    }

    // what the host can't store (e.g. hidden without extended attributes) is ignored, and like before, the ST doesn't
    // get an error even when setting failed - some programs might not expect that
    if(ldp_setAttributes(hostName, attrAtariNew)) {
        logHdd(LOG_DEBUG, "TranslatedDisk::onFattrib() -- attributes %x set on %s", (int)attrAtariNew, hostName.c_str());
    } else {
        logHdd(LOG_ERROR, "TranslatedDisk::onFattrib() -- setting attributes %x on %s failed : %s", (int)attrAtariNew, hostName.c_str(), strerror(errno));
    }

    dataTrans->setStatus(attrAtariNew);                             // like TOS: SET returns the new attribs
}

// notes to Fcreate on TOS 2.06
// 1st  handle returned:  6
// last handle returned: 45
// Calling fdup eats some handles, so then the 1st handle starts at higher number, but still ends up on 45
// On the atari side we could convert CosmosEx handles from 0-40 to 100-140 (or similar) to identify CosmosEx handles

void TranslatedDisk::onFcreate(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    // Wildcards: TOS 4 refuses them. TOS 1.04 - 3.06 create a file with '?' in its name ('*' fills the rest of the name /
    // extension with '?', 'STAR*.TXT' -> 'STAR????.TXT'). Intentional, to reproduce TOS behavior - some old software
    // might rely on it. The '?' is stored on the host as U+FF1F (ldp_atariNameToHost), '?' is invalid on Windows / FAT.
    bool wildcardName = false;
    if(pathContainsWildCards((char *) (dataBuffer + 1))) {
        std::string path = (char *) (dataBuffer + 1);
        size_t lastSep = path.find_last_of("\\/:");
        size_t nameStart = (lastSep == std::string::npos) ? 0 : lastSep + 1;

        if(isTos4() || path.find_first_of("?*") < nameStart) {     // TOS 4, or a wildcard in a folder name
            dataTrans->setStatus(isTos4() ? EBADRQ : EACCDN);
            return;
        }

        std::string name = path.substr(nameStart);
        path.resize(nameStart);
        path += expandStarToQuestionMarks(name);
        strncpy((char *) (dataBuffer + 1), path.c_str(), 510);
        dataBuffer[511] = 0;
        wildcardName = true;
    }

    uint8_t attribs = dataBuffer[0];

    std::string atariName, hostName;

    convertAtariASCIItoPc((char *) (dataBuffer + 1));               // try to fix the path with only allowed chars
    atariName =           (char *) (dataBuffer + 1);                // get file name

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(atariName, fullAtariPath, atariDriveIndex, hostName, waitingForMount);

    if(!res) {                                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onFcreate - %s - createFullAtariPath failed", atariName.c_str());

        dataTrans->setStatus(E_NOTHANDLED);                         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFcreate -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    if(isReadOnlyDrive(atariDriveIndex)) {                // config drive - the ST must not change it
        logHdd(LOG_DEBUG, "TranslatedDisk::onFcreate - drive %c: is read only", 'A' + atariDriveIndex);
        dataTrans->setStatus(EACCDN);
        return;
    }

    if(wildcardName) {                                              // '?' in the name - only if it's not an existing file's
        size_t lastSep = hostName.find_last_of('/');                // long name (then no '?' is left in hostName)
        size_t nameStart = (lastSep == std::string::npos) ? 0 : lastSep + 1;
        std::string questionMark;                                   // the host char for '?' (the rest is host chars already)
        ldp_atariNameToHost("?", questionMark, true);

        std::string hostFileName;
        for(size_t i=nameStart; i<hostName.size(); i++) {
            if(hostName[i] == '?') {
                hostFileName += questionMark;
            } else {
                hostFileName += hostName[i];
            }
        }
        hostName = hostName.substr(0, nameStart) + hostFileName;
    }

    int index = findEmptyFileSlot();

    if(index == -1) {                                               // no place for new file? No more handles.
        logHdd(LOG_DEBUG, "TranslatedDisk::onFcreate - %s - no empty slot", atariName.c_str());

        dataTrans->setStatus(ENHNDL);
        return;
    }

    if(hostPathExists(hostName, true) && hostFileIsReadOnly(hostName)) {     // TOS doesn't overwrite read only files
        logHdd(LOG_ERROR, "TranslatedDisk::onFcreate - %s - existing file is read only, fail!", hostName.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    // create file and close it
    FILE *f = fopen(hostName.c_str(), "wb+");                       // write/update - create empty / truncate existing

    if(!f) {
        int error = errno;
        int status;

        switch(error) {
            case ENFILE:
            case EMFILE:
                status = ENHNDL;                       // no more file handles left
                break;
            case ENOENT:
                status = EPTHNF;                       // Access path is incorrect
                break;
            default:
                status = EACCDN;                       // if failed to create, access error
        }

        logHdd(LOG_ERROR, "TranslatedDisk::onFcreate - %s - fopen failed : %s (ERROR %d)", hostName.c_str(), strerror(errno), status);
        dataTrans->setStatus(status);
        return;
    }

    fclose(f);

    // now open the file again
    f = fopen(hostName.c_str(), "rb+");                             // read/update - file must exist

    if(!f) {
        logHdd(LOG_ERROR, "TranslatedDisk::onFcreate - %s - fopen failed for reopening", hostName.c_str());

        dataTrans->setStatus(EACCDN);                               // if failed to create, access error
        return;
    }

    // now set its attributes (also when 0 - an overwritten file gets new ones) - only after reopening,
    // read only would not let us open it for writing (unless root)
    attribs = (attribs & (FA_READONLY | FA_HIDDEN | FA_SYSTEM)) | FA_ARCHIVE;  // TOS 1.04+: every new file is 'archive'
    if(!ldp_setAttributes(hostName, attribs)) {
        logHdd(LOG_ERROR, "TranslatedDisk::onFcreate -- setting attributes %x on %s failed : %s", (int)attribs, hostName.c_str(), strerror(errno));
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFcreate - %s - success, index is: %d", hostName.c_str(), index);

    fileOpened(index, f, hostName);                                 // store the params

    dataTrans->setStatus(files[index].atariHandle);                 // return the handle
}

void TranslatedDisk::onFopen(uint8_t *cmd)
{
    bool res;

    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        dataTrans->setStatus(EINTRN);
        return;
    }

    uint8_t mode = dataBuffer[0];

    std::string atariName, hostName;

    convertAtariASCIItoPc((char *) (dataBuffer + 1));               // try to fix the path with only allowed chars
    atariName =           (char *) (dataBuffer + 1);                // get file name

    // like TOS: '/' is not a separator, and an empty name (also 'A\\B', 'A\') is not found - the host path would
    // have found the dir or the file anyway
    {
        std::string chk = atariName;
        if(chk.size() >= 2 && chk[1] == ':') {
            chk = chk.substr(2);
        }

        if(chk.empty() || chk.find('/') != std::string::npos || chk[chk.size() - 1] == '\\' || chk.find("\\\\") != std::string::npos) {
            logHdd(LOG_DEBUG, "TranslatedDisk::onFopen - %s - bad name", atariName.c_str());
            uint8_t err = EFILNF;
            if(isTos4() && chk.empty()) {
                err = EBADRQ;
            } else if(isTos4() && chk[chk.size() - 1] == '\\') {
                err = EPTHNF;
            }
            dataTrans->setStatus(err);
            return;
        }
    }

    bool        waitingForMount;
    int         atariDriveIndex;
    std::string fullAtariPath;
    res = createFullAtariPathAndFullHostPath(atariName, fullAtariPath, atariDriveIndex, hostName, waitingForMount);

    if(!res) {                                                      // the path doesn't bellong to us?
        logHdd(LOG_ERROR, "TranslatedDisk::onFopen - %s - createFullAtariPath failed", atariName.c_str());

        dataTrans->setStatus(E_NOTHANDLED);                         // if we don't have this, not handled
        return;
    }

    if(waitingForMount) {                           // if the path will be available in a while, but we're waiting for mount to finish now
        logHdd(LOG_DEBUG, "TranslatedDisk::onFopen -- waiting for mount, call this function again to succeed later.");

        dataTrans->setStatus(E_WAITING_FOR_MOUNT);
        return;
    }

    int index = findEmptyFileSlot();

    if(index == -1) {                                               // no place for new file? No more handles.
        logHdd(LOG_ERROR, "TranslatedDisk::onFopen - %s - no empty slot, failed", atariName.c_str());

        dataTrans->setStatus(ENHNDL);
        return;
    }

    // opening for S_WRITE doesn't truncate file, but allows changing content (tested with PRGFLAGS.PRG)
    const char *fopenMode;

    const char *mode_S_READ       = "rb";
    const char *mode_S_WRITE      = "rb+";
    const char *mode_S_READWRITE  = "rb+";

    mode = mode & 0x07;         // leave only lowest 3 bits

    bool justRead = false;

    switch(mode) {
        case 0:     fopenMode = mode_S_READ;        justRead = true;    break;
        case 1:     fopenMode = mode_S_WRITE;                           break;
        case 2:     fopenMode = mode_S_READWRITE;                       break;
        default:    fopenMode = mode_S_READ;        justRead = true;    break;
    }

    if(pathContainsWildCards(lastAtariName(atariName.c_str()).c_str())) {  // TOS opens the first file matching it
        if(isTos4()) {                          // ... but not TOS 4
            dataTrans->setStatus(EBADRQ);
            return;
        }

        if(!findFirstMatchingFile(fullAtariPath, atariDriveIndex, hostName)) {
            dataTrans->setStatus(EFILNF);
            return;
        }
    }

    if(hostDirExists(hostName)) {               // a dir can't be opened - TOS 1.04+: file not found
        dataTrans->setStatus(isTos4() ? EACCDN : EFILNF);
        return;
    }

    if(!hostPathExists(hostName, true)) {       // Fopen() never creates a file, so it must exist in any mode
        logHdd(LOG_ERROR, "TranslatedDisk::onFopen - %s - the file does not exist, failed!", hostName.c_str());

        dataTrans->setStatus(EFILNF);           // quit with FILE NOT FOUND
        return;
    }

    if(!justRead && (isReadOnlyDrive(atariDriveIndex) || hostFileIsReadOnly(hostName))) {  // WRITE mode and file / drive is read only? quit
        logHdd(LOG_ERROR, "TranslatedDisk::onFopen - %s - fopen mode is write, but file is read only, fail!", hostName.c_str());

        dataTrans->setStatus(EACCDN);
        return;
    }

    // create file and close it
    // TOS doesn't check the mode on Fwrite() - writing through a handle opened for reading (mode 0) works. Intentional, to
    // reproduce TOS behavior: mode 0 opens the file for writing too, if it's writable (read only files / drive: just read).
    if(justRead && !isReadOnlyDrive(atariDriveIndex) && !hostFileIsReadOnly(hostName)) {
        fopenMode = mode_S_READWRITE;
    }

    FILE *f = fopen(hostName.c_str(), fopenMode);                   // open according to required mode

    if(!f && fopenMode != mode_S_READ && justRead) {                // can't write it after all (e.g. host permissions)? just read
        f = fopen(hostName.c_str(), mode_S_READ);
    }

    if(!f) {
        logHdd(LOG_ERROR, "TranslatedDisk::onFopen - %s - fopen failed!", hostName.c_str());

        dataTrans->setStatus(EACCDN);                               // if failed to create, access error
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFopen - %s - success, index is %d", hostName.c_str(), index);

    fileOpened(index, f, hostName);                                 // store the params

    dataTrans->setStatus(files[index].atariHandle);                 // return the handle
}

// When a host file was created: birth time if the filesystem keeps it, else its modification time. Used to find the
// 'first' file - TOS goes through the dir in slot order, which is creation order unless a slot got reused.
static bool hostCreationTime(const std::string &hostPath, struct timespec &ts)
{
#ifdef STATX_BTIME
    struct statx stx;
    if(statx(AT_FDCWD, hostPath.c_str(), 0, STATX_BTIME | STATX_MTIME, &stx) == 0) {
        struct statx_timestamp t = (stx.stx_mask & STATX_BTIME) ? stx.stx_btime : stx.stx_mtime;
        ts.tv_sec  = t.tv_sec;
        ts.tv_nsec = t.tv_nsec;
        return true;
    }
#endif
    struct stat st;
    if(stat(hostPath.c_str(), &st) != 0) {
        return false;
    }
#ifdef __APPLE__
    ts = st.st_mtimespec;
#else
    ts = st.st_mtim;
#endif
    return true;
}

// fullAtariPath ends with a wildcard name - find the first file (not dir / hidden / system, like Fsfirst() with attribs
// 0) matching it, return its host path. 'First' like on TOS: the oldest one (see hostCreationTime), then by name -
// the host lists a dir in its own order.
bool TranslatedDisk::findFirstMatchingFile(const std::string &fullAtariPath, int atariDriveIndex, std::string &hostPath)
{
    std::string searchHostPath;
    createFullHostPath(fullAtariPath, atariDriveIndex, searchHostPath);

    SearchParams sp;
    sp.path = searchHostPath;
    sp.attribs = 0;
    sp.addUpDir = false;
    sp.internal = NULL;

    std::string atariDir = fullAtariPath;
    size_t sep = atariDir.rfind('/');
    atariDir = (sep == std::string::npos) ? std::string("") : atariDir.substr(0, sep);

    bool found = false;
    std::string bestName;
    struct timespec bestTime = {0, 0};

    DiskItem di;
    while(ldp_findFirstAndNext(sp, di)) {
        if(!tosAttribsMatch(di.attribs, 0)) {
            continue;
        }

        std::string matchHostPath;
        createFullHostPath(atariDir + "/" + di.name, atariDriveIndex, matchHostPath);

        struct timespec ts = {0, 0};
        hostCreationTime(matchHostPath, ts);

        bool better = !found || ts.tv_sec < bestTime.tv_sec ||
                      (ts.tv_sec == bestTime.tv_sec && (ts.tv_nsec < bestTime.tv_nsec ||
                      (ts.tv_nsec == bestTime.tv_nsec && di.name < bestName)));
        if(better) {
            found    = true;
            bestName = di.name;
            bestTime = ts;
            hostPath = matchHostPath;
        }
    }

    if(found) {
        logHdd(LOG_DEBUG, "TranslatedDisk::findFirstMatchingFile - %s -> %s", fullAtariPath.c_str(), hostPath.c_str());
    }
    return found;
}

void TranslatedDisk::onFclose(uint8_t *cmd)
{
    int handle = cmd[5];

    int index = findFileHandleSlot(handle);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        logHdd(LOG_DEBUG, "TranslatedDisk::onFclose - handle %d not found, not handled", handle);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    bool res = dataTrans->recvData(dataBuffer, 16);                 // get data from Hans -- this is now here just to tell the whole software chain that this is a DMA WRITE operation (no real data needed)

    if(!res) {                                                      // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onFclose - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFclose - closing handle %d (index %d)", handle, index);

    bool deleted = files[index].deleted;                            // Fdelete()-d while open (TOS 1.04 - 3.06 only)
    closeFileByIndex(index);                                        // close the file (keeps its date like TOS), clear the struct

    dataTrans->setStatus(deleted ? EINTRN : E_OK);                  // intentional: TOS 1.04 - 3.06 return EINTRN for a deleted file
}

void TranslatedDisk::onFdatime(uint8_t *cmd)
{
    int param       = cmd[5];
    int handle      = param & 0x7f;             // lowest 7 bits
    int setNotGet   = param >> 7;               // highest bit

    uint16_t atariTime = 0, atariDate = 0;

    atariTime       = Utils::getWord(cmd + 6);         // retrieve the time and date from command from ST
    atariDate       = Utils::getWord(cmd + 8);

    int index = findFileHandleSlot(handle);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    if(setNotGet && isOnReadOnlyDrive(files[index].hostPath)) {    // SET on a file from config drive? it must not change
        logHdd(LOG_DEBUG, "TranslatedDisk::onFdatime - %s is on read only drive", files[index].hostPath.c_str());
        dataTrans->setStatus(EACCDN);
        return;
    }

    if(setNotGet) {                                                 // on SET
        tm          timeStruct;
        time_t      timeT;
        utimbuf     uTimBuf;

        Utils::fileDateTimeToHostTime(atariDate, atariTime, &timeStruct);   // convert atari date and time to struct tm
        //timeT = timelocal(&timeStruct);                               // convert tm to time_t
        timeT = mktime(&timeStruct);                                // convert tm to time_t
        logHdd(LOG_DEBUG, "TranslatedDisk::onFdatime %hu %hu => %d (%04d-%02d-%02d %02d:%02d:%02d)",
                   atariTime, atariDate, timeT, timeStruct.tm_year+1900, timeStruct.tm_mon+1, timeStruct.tm_mday,
                   timeStruct.tm_hour, timeStruct.tm_min, timeStruct.tm_sec);

        uTimBuf.actime  = timeT;                                    // store access time
        uTimBuf.modtime = timeT;                                    // store modification time

        int ires = utime(files[index].hostPath.c_str(), &uTimBuf);  // try to set the access and modification time
        files[index].keepTime = timeT;                              // later writes don't change it (TOS behavior, see keepTime)

        if(ires != 0) {                                             // if failed to set the date and time, fail
            dataTrans->setStatus(EINTRN);
            return;
        }

        // TOS stores any date / time, also invalid ones (0xffff) and gives them back as they are - the host time can't
        // hold those (mktime() turns month 15 into next year's March), so keep them next to it
        tm back;
        bool same = localtime_r(&timeT, &back) != NULL && Utils::fileTimeToAtariDate(&back) == atariDate && Utils::fileTimeToAtariTime(&back) == atariTime;
        ldp_setRawDateTime(files[index].hostPath, timeT, atariDate, atariTime, !same);
    } else {                                                        // on GET
        int res;
        struct stat attr;
        res = stat(files[index].hostPath.c_str(), &attr);           // get the file status

        if(res != 0) {
            logHdd(LOG_ERROR, "TranslatedDisk::appendFoundToFindStorage -- stat(%s) failed", files[index].hostPath.c_str());
            dataTrans->setStatus(EINTRN);
            return;
        }

        time_t fileTime = files[index].written ? files[index].keepTime : attr.st_mtime; // written: the date it will get back on close

        tm timeStruct;
        tm *time = localtime_r(&fileTime, &timeStruct);            // convert time_t to tm structure, NULL on failure

        if(time == NULL) {
            logHdd(LOG_ERROR, "TranslatedDisk::onFdatime -- localtime_r() failed for %s", files[index].hostPath.c_str());
            dataTrans->setStatus(EINTRN);
            return;
        }

        uint16_t atariTime = Utils::fileTimeToAtariTime(time);
        uint16_t atariDate = Utils::fileTimeToAtariDate(time);
        ldp_getRawDateTime(files[index].hostPath, fileTime, atariDate, atariTime);    // set invalid by Fdatime? that one

        dataTrans->addDataWord(atariTime);
        dataTrans->addDataWord(atariDate);
        dataTrans->padDataToMul16();
    }

    dataTrans->setStatus(E_OK);                                // ok!
}

void TranslatedDisk::onFread(uint8_t *cmd)
{
    int atariHandle         = cmd[5];
    uint32_t byteCount         = Utils::get24bits(cmd + 6);
    int seekOffset          = (signed char) cmd[9];

    int index = findFileHandleSlot(atariHandle);

    logHdd(LOG_DEBUG, "TranslatedDisk::onFread - atariHandle: %d, byteCount: %d, seekOffset: %d", (int) atariHandle, (int) byteCount, (int) seekOffset);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        logHdd(LOG_DEBUG, "TranslatedDisk::onFread - atari handle %d not found, not handling", atariHandle);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    if(byteCount > (254 * 512)) {                                   // requesting to transfer more than 254 sectors at once? fail!
        logHdd(LOG_ERROR, "TranslatedDisk::onFread - trying to transfer more than MAX SECTORS in one transfer (byteCount: %d)", byteCount);

        dataTrans->setStatus(EINTRN);
        return;
    }

    if(seekOffset != 0) {                                           // if we should seek before read
        int res = fseek(files[index].hostHandle, seekOffset, SEEK_CUR);

        if(res != 0) {                                              // if seek failed
            logHdd(LOG_ERROR, "TranslatedDisk::onFread - fseek %d failed", seekOffset);

            dataTrans->setStatus(EINTRN);
            return;
        }
    }

    // read just what was requested - the padding to multiple of 16 is added to transfer only, not read from file
    uint32_t cnt = fread (dataBuffer, 1, byteCount, files[index].hostHandle);
    dataTrans->addDataBfr(dataBuffer, cnt, false);  // then store the data
    dataTrans->padDataToMul16();

    files[index].lastDataCount = cnt;                       // store how much data was read

    if(cnt == byteCount) {                                  // if we read data count as requested
        logHdd(LOG_DEBUG, "TranslatedDisk::onFread - all %d bytes transfered", byteCount);

        dataTrans->setStatus(RW_ALL_TRANSFERED);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFread - only %d bytes out of %d bytes transfered", cnt, byteCount);

    dataTrans->setStatus(RW_PARTIAL_TRANSFER);
}

void TranslatedDisk::onFwrite(uint8_t *cmd)
{
    int atariHandle         = cmd[5];
    uint32_t byteCount         = Utils::get24bits(cmd + 6);

    int index = findFileHandleSlot(atariHandle);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        logHdd(LOG_ERROR, "TranslatedDisk::onFwrite - atariHandle %d not found, not handled", atariHandle);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    if(byteCount > (254 * 512)) {                                   // requesting to transfer more than 254 sectors at once? fail!
        logHdd(LOG_ERROR, "TranslatedDisk::onFwrite - trying to transfer more than MAX SECTORS count of bytes (%d)", byteCount);

        dataTrans->setStatus(EINTRN);
        return;
    }

    int mod = byteCount % 16;       // how many we got in the last 1/16th part?
    int pad = 0;

    if(mod != 0) {
        pad = 16 - mod;             // how many we need to add to make count % 16 equal to 0?
    }

    uint32_t transferSizeBytes = byteCount + pad;

    bool res;
    res = dataTrans->recvData(dataBuffer, transferSizeBytes);   // get data from Hans

    if(!res) {                                                  // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onFwrite - failed to get data from Hans");

        dataTrans->setStatus(EINTRN);
        return;
    }

    uint32_t bWritten = fwrite(dataBuffer, 1, byteCount, files[index].hostHandle);    // write the data

    files[index].lastDataCount = bWritten;                      // store data written count

    if(bWritten > 0) {
        fileWritten(index);                                     // flush, other handles of the file see it, keep the date on close
    }

    if(bWritten != byteCount) {                                 // when didn't write all the data
        logHdd(LOG_DEBUG, "TranslatedDisk::onFwrite - didn't write all data - only %d bytes out of %d were written", bWritten, byteCount);

        dataTrans->setStatus(RW_PARTIAL_TRANSFER);
        return;
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onFwrite - all %d bytes were written", bWritten);
    dataTrans->setStatus(RW_ALL_TRANSFERED);                    // when all the data was written
}

void TranslatedDisk::onRWDataCount(uint8_t *cmd)                   // when Fread / Fwrite doesn't process all the data, this returns the count of processed data
{
    int atariHandle = cmd[5];
    int index       = findFileHandleSlot(atariHandle);

    if(index == -1) {                                           // handle not found? not handled, try somewhere else
        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    dataTrans->addDataDword(files[index].lastDataCount);
    dataTrans->padDataToMul16();

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onFseek(uint8_t *cmd)
{
    // get seek params
    int32_t    offset      = (int32_t) Utils::getDword(cmd + 5);  // signed - SEEK_CUR / SEEK_END can go backwards
    uint8_t    atariHandle = cmd[9];
    uint8_t    seekMode    = cmd[10];

    int index = findFileHandleSlot(atariHandle);

    logHdd(LOG_DEBUG, "TranslatedDisk::onFseek - atariHandle: %d, offset: %d, seekMode: %d", (int) atariHandle, (int) offset, (int) seekMode);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        logHdd(LOG_DEBUG, "TranslatedDisk::onFseek - atariHandle %d not found, not handled", atariHandle);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    int hostSeekMode = SEEK_SET;
    switch(seekMode) {
        case 0: hostSeekMode = SEEK_SET; break;
        case 1: hostSeekMode = SEEK_CUR; break;
        case 2: hostSeekMode = SEEK_END; break;
    }

    // TOS doesn't allow seeking outside of the file - returns ERANGE and the position stays where it was
    FILE *fh        = files[index].hostHandle;
    long  curPos    = ftell(fh);
    long  fileSize  = -1;

    if(curPos != -1 && fseek(fh, 0, SEEK_END) == 0) {
        fileSize = ftell(fh);
        fseek(fh, curPos, SEEK_SET);        // back where we were
    }

    if(curPos != -1 && fileSize != -1) {
        long base   = (hostSeekMode == SEEK_SET) ? 0 : ((hostSeekMode == SEEK_CUR) ? curPos : fileSize);
        long target = base + offset;

        if(target < 0 || target > fileSize) {
            logHdd(LOG_DEBUG, "TranslatedDisk::onFseek - target position %ld is outside of file (size %ld) - ERANGE", target, fileSize);

            dataTrans->setStatus(ERANGEERROR);
            return;
        }
    }

    int iRes = fseek(fh, offset, hostSeekMode);

    if(iRes != 0) {                         // on ERROR
        logHdd(LOG_ERROR, "TranslatedDisk::onFseek - fseek %d, %d failed", offset, hostSeekMode);

        dataTrans->setStatus(EINTRN);
        return;
    }

    /* now for the atari specific stuff - return current file position */
    int pos = ftell(files[index].hostHandle);                       // get stream position

    if(pos == -1) {                                                 // failed to get position?
        logHdd(LOG_ERROR, "TranslatedDisk::onFseek - ftell failed");

        dataTrans->setStatus(EINTRN);
        return;
    }

    uint32_t bytesToEnd = getByteCountToEOF(files[index].hostHandle);  // get count of bytes to EOF

    logHdd(LOG_DEBUG, "TranslatedDisk::onFseek - ok, current position is %d, and we got %d bytes to end of file", pos, (int) bytesToEnd);

    dataTrans->addDataDword(pos);                                   // return the position in file
    dataTrans->addDataDword(bytesToEnd);                            // also byte count to end of file
    dataTrans->padDataToMul16();

    dataTrans->setStatus(E_OK);                                     // OK!
}

void TranslatedDisk::onFtell(uint8_t *cmd)
{
    int handle = cmd[5];

    int index = findFileHandleSlot(handle);

    if(index == -1) {                                               // handle not found? not handled, try somewhere else
        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    int pos = ftell(files[index].hostHandle);                       // get stream position

    if(pos == -1) {                                                 // failed to get position?
        dataTrans->setStatus(EINTRN);
        return;
    }

    dataTrans->addDataDword(pos);                                   // return the position padded with zeros
    dataTrans->padDataToMul16();

    dataTrans->setStatus(E_OK);                                     // OK!
}

int TranslatedDisk::findEmptyFileSlot(void)
{
    for(int i=0; i<MAX_FILES; i++) {
        if(files[i].hostHandle == 0) {
            return i;
        }
    }

    return -1;
}

int TranslatedDisk::findFileHandleSlot(int atariHandle)
{
    if(atariHandle < 0 || atariHandle >= MAX_FILES) {      // our handles are slot indexes 0 .. MAX_FILES-1, anything else isn't ours
        return -1;
    }

    for(int i=0; i<MAX_FILES; i++) {
        if(files[i].hostHandle != NULL && files[i].atariHandle == atariHandle) {   // only open slots - empty slot's EIHNDL marker must never match
            return i;
        }
    }

    return -1;
}

// BIOS functions we need to support
void TranslatedDisk::onDrvMap(uint8_t *cmd)
{
    uint16_t drives = getDrivesBitmap();

    if(logLevel >= LOG_DEBUG) {
        char tmp2[3];
        memset(tmp2, 0, 3);

        char tmp[128];
        strcpy(tmp, "TranslatedDisk::onDrvMap -- translated drives: ");
        for(int i=2; i<16; i++) {
            if(drives & (1 << i)) {
                tmp2[0] = 'A' + i;
                strcat(tmp, tmp2);
            }
        }

        logHdd(LOG_DEBUG, tmp);
    }

    dataTrans->addDataWord(drives);         // drive bits
    dataTrans->addDataWord(0);              // add empty uint16_t - for future extension to 32 drives

    dataTrans->padDataToMul16();            // pad to multiple of 16

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onMediach(uint8_t *cmd)
{
    uint16_t mediach = 0;
    int chgCount = 0;

    for(int i=2; i<MAX_DRIVES; i++) {       // create media changed bits
        if(conf[i].enabled && conf[i].mediaChanged) {
            mediach |= (1 << i);            // set the bit

            logHdd(LOG_DEBUG, "TranslatedDisk::onMediach() - drive %c: changed", 'A' + i);
            chgCount++;
        }
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::onMediach() - drives changed count: %d", chgCount);

    dataTrans->addDataWord(mediach);
    dataTrans->padDataToMul16();            // pad to multiple of 16

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onGetbpb(uint8_t *cmd)
{
    uint16_t drive = cmd[5];

    if(drive >= MAX_DRIVES || !conf[drive].enabled) {   // index would be out of range, or drive not enabled?
        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    conf[drive].mediaChanged = false;                   // mark as media not changed
    onPexec_getBpb(cmd);                                // let just always use Pexec() RAW drive BPB
}

void TranslatedDisk::atariFindAttribsToString(uint8_t attr, std::string &out)
{
    out = "";

    if(attr & FA_READONLY)  out += "FA_READONLY ";
    if(attr & FA_HIDDEN)    out += "FA_HIDDEN ";
    if(attr & FA_SYSTEM)    out += "FA_SYSTEM ";
    if(attr & FA_VOLUME)    out += "FA_VOLUME ";
    if(attr & FA_DIR)       out += "FA_DIR ";
    if(attr & FA_ARCHIVE)   out += "FA_ARCHIVE ";

    if(out.empty()) {
        out = "(none)";
    }
}

void TranslatedDisk::onGetFileGroup(uint8_t *cmd)
{
    int index = findFileHandleSlot(cmd[5]);

    if(index == -1) {                               // handle not found? not handled, try somewhere else
        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    int group = index;
    for(int i=0; i<index; i++) {                    // the lowest handle open on the same host file
        if(files[i].hostHandle != NULL && sameHostFile(i, index)) {
            group = i;
            break;
        }
    }

    dataTrans->addDataByte(files[group].atariHandle);
    dataTrans->padDataToMul16();
    dataTrans->setStatus(E_OK);
}

std::string TranslatedDisk::expandStarToQuestionMarks(const std::string &name)
{
    std::string out;
    size_t dot = name.find('.');
    std::string parts[2] = { name.substr(0, dot), (dot == std::string::npos) ? "" : name.substr(dot + 1) };
    size_t sizes[2] = { 8, 3 };

    for(int p=0; p<2; p++) {
        std::string part = parts[p];
        size_t star = part.find('*');

        if(star != std::string::npos) {             // '*' -> '?' up to the end of the 8 / 3 chars field
            part.resize(star);
            if(part.size() < sizes[p]) {
                part.resize(sizes[p], '?');
            }
        }

        if(p == 1) {
            if(dot == std::string::npos) {
                break;
            }
            out += '.';
        }
        out += part;
    }

    return out;
}

void TranslatedDisk::getByteCountToEndOfFile(uint8_t *cmd)
{
    int atariHandle = cmd[5];

    int index = findFileHandleSlot(atariHandle);

    if(index == -1) {                               // handle not found? not handled, try somewhere else
        logHdd(LOG_DEBUG, "TranslatedDisk::getByteCountToEndOfFile - atari handle %d not found, not handling", atariHandle);

        dataTrans->setStatus(E_NOTHANDLED);
        return;
    }

    FILE *f = files[index].hostHandle;              // store the handle to 'f'

    uint32_t bytesToEnd = getByteCountToEOF(f);

    //-----------
    // now send it to ST
    logHdd(LOG_DEBUG, "TranslatedDisk::getByteCountToEndOfFile - for atari handle %d - there are %d bytes until the end of file", atariHandle, (int) bytesToEnd);

    dataTrans->addDataDword(bytesToEnd);            // store the byte count to buffer
    dataTrans->padDataToMul16();

    dataTrans->setStatus(E_OK);
}

uint32_t TranslatedDisk::getByteCountToEOF(FILE *f)
{
    if(!f) {
        return 0;
    }

    // find out and calculate, how many bytes there are until the end of file from current position
    uint32_t posCurrent, posEnd, bytesToEnd;

    posCurrent = ftell(f);                          // store current position from start
    fseek(f, 0, SEEK_END);                          // move to the end of file
    posEnd = ftell(f);                              // store the position of the end of file
    fseek(f, posCurrent, SEEK_SET);                 // restore the position to what it was before

    bytesToEnd = posEnd - posCurrent;               // calculate how many bytes there are until the end of file

    return bytesToEnd;
}

void TranslatedDisk::onTestRead(uint8_t *cmd)
{
    int     byteCount   = Utils::get24bits(cmd + 5);    // 5,6,7 -- byte count
    uint16_t    xorVal      = Utils::getWord(cmd + 8);      // 8,9   -- xor value

    byteCount = (byteCount < ACSI_MAX_TRANSFER_SIZE_BYTES) ? byteCount : ACSI_MAX_TRANSFER_SIZE_BYTES;      // if would try to send too much data (that would cause a crash), limit it

    int i;
    uint16_t counter = 0;
    for(i=0; i<byteCount; i += 2) {
        dataTrans->addDataWord(counter ^ xorVal);       // store word
        counter++;
    }

    if(byteCount & 1) {                                 // odd number of bytes? add last byte
        uint8_t lastByte = (counter ^ xorVal) >> 8;
        dataTrans->addDataByte(lastByte);
    }

    dataTrans->padDataToMul16();
    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onTestWrite(uint8_t *cmd)
{
    int     byteCount   = Utils::get24bits(cmd + 5);    // 5,6,7 -- byte count
    uint16_t    xorVal      = Utils::getWord(cmd + 8);      // 8,9   -- xor value

    byteCount = (byteCount < ACSI_MAX_TRANSFER_SIZE_BYTES) ? byteCount : ACSI_MAX_TRANSFER_SIZE_BYTES;      // if would try to send too much data (that would cause a crash), limit it

    bool res = dataTrans->recvData(dataBuffer, byteCount);   // get data from Hans

    if(!res) {
        logHdd(LOG_ERROR, "TranslatedDisk::onTestWrite - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    int i;
    uint16_t counter = 0;
    for(i=0; i<byteCount; i += 2) {                     // verify all data words
        uint16_t valSt  = Utils::getWord(dataBuffer + i);

        uint16_t valGen = counter ^ xorVal;
        counter++;

        if(valSt != valGen) {                           // data mismatch? fail
            logHdd(LOG_ERROR, "TranslatedDisk::onTestWrite - data check failed on byte %d out of %d, values: %04X != %04X", i, byteCount, valSt, valGen);

            int iFail = i;
            int start = MAX(i - 6, 0);                  // go 6 bytes back before error, if it would be bellow index 0, just use 0

            for(i=start; i<(start + 12); i += 2) {      // put 6 uint16_t values into log to see them
                uint16_t valSt  = Utils::getWord(dataBuffer + i);
                logHdd(LOG_DEBUG, "  [%d] %04X %s", i, valSt, (i == iFail) ? "<--- BAD" : "");
            }

            dataTrans->setStatus(E_CRC);
            return;
        }
    }

    if(byteCount & 1) {                                 // odd number of bytes? verify last byte
        uint8_t lastByteGen = (counter ^ xorVal) >> 8;
        uint8_t lastByteSt  = dataBuffer[i];

        if(lastByteSt != lastByteGen) {                 // data mismatch? fail
            dataTrans->setStatus(E_CRC);
            return;
        }
    }

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onTestGetACSIids(uint8_t *cmd)
{
    AcsiIDinfo  acsiIdInfo;
    Settings s(mac);
    s.loadAcsiIDs(&acsiIdInfo);                                 // read the list of device types from settings

    for(int id=0; id<8; id++) {                                 // now store it one after another to buffer
        dataTrans->addDataByte(acsiIdInfo.acsiIDdevType[id]);
    }

    dataTrans->addDataByte(acsiIdInfo.enabledIDbits);           // store the enabled ACSI IDs

    dataTrans->padDataToMul16();                                // pad to multiple of 16
    dataTrans->setStatus(E_OK);
}

int TranslatedDisk::findCurrentIDforDevType(int devType, AcsiIDinfo *aii)
{
    int id;

    for(id=0; id<8; id++) {
        if(aii->acsiIDdevType[id] == devType) {
            return id;
        }
    }

    return -1;
}

void TranslatedDisk::onSetACSIids(uint8_t *cmd)
{
    bool res = dataTrans->recvData(dataBuffer, 16);         // get data from Hans

    if(!res) {                                              // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onSetACSIids - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    // function deprecated - no setting of IDs from Atari side

    dataTrans->setStatus(E_OK);
}
