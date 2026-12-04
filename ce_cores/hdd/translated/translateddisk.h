// vim: expandtab shiftwidth=4 tabstop=4
#ifndef TRANSLATEDDISK_H
#define TRANSLATEDDISK_H

#include <stdio.h>
#include <string>
#include <time.h>
#include <vector>
#include <map>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../../libdospath/libdospath.h"
#include "../../misc/settings.h"
#include "findstorage.h"

class ConfigService;
class ScreencastService;
class DateAcsiCommand;
class ScreencastAcsiCommand;
class AcsiDataTrans;

// this version number should be increased whenever command, data or status part of translated disk has changed - to enable CE_DD vs. Main App pairing.
// The CE_DD should check this version number and it this doesn't match expectations, it should refuse to work.
#define TRANSLATEDDISK_VERSION  0x0101

typedef struct {
    bool        enabled;
    bool        mediaChanged;

    std::string hostRootPath;               // where is the root on host file system
    std::string label;						// "DOS" label
    std::string currentAtariPath;           // what is the current path on this drive
} TranslatedConf;

typedef struct {
    FILE *hostHandle;                       // file handle for all the work with the file on host
    uint8_t atariHandle;                       // file handle used on Atari
    std::string hostPath;                   // where is the file on host file system

    uint32_t lastDataCount;                    // stores the data count that got on the last read / write operation

    // TOS 1.04 - 3.06 don't change the date of a file when writing to it - the date from Fopen() / Fcreate() / Fdatime()
    // stays (TOS 4 updates it). Intentional, to reproduce TOS behavior: on close of a written file its host mtime is set
    // back to keepTime ('written' is never set on TOS 4).
    time_t keepTime;
    bool   written;

    // TOS 1.04 - 3.06: Fdelete() of an open file deletes it, but the following Fclose() returns EINTRN. Intentional,
    // to reproduce TOS behavior (TOS 4 closes it fine).
    bool   deleted;
} TranslatedFiles;

#define MAX_FILES       40                  // maximum open files count, 40 is the value from EmuTOS
#define MAX_DRIVES      16

#define MAX_FIND_STORAGES               32

//---------------------------------------
// Pexec() image stuff
// whole image size
#define PEXEC_DRIVE_SIZE_BYTES          (5 * 1024 * 1024)
#define PEXEC_DRIVE_SIZE_SECTORS        (PEXEC_DRIVE_SIZE_BYTES / 512)

// FAT size
#define PEXEC_FAT_BYTES_NEEDED          (PEXEC_DRIVE_SIZE_SECTORS * 2)
#define PEXEC_FAT_SECTORS_NEEDED        (PEXEC_FAT_BYTES_NEEDED / 512)

// image size usable for data = whole image size - 2 * fat size
#define PEXEC_DRIVE_USABLE_SIZE_SECTORS (PEXEC_DRIVE_SIZE_SECTORS - (2 * PEXEC_FAT_SECTORS_NEEDED) - 10)
#define PEXEC_DRIVE_USABLE_SIZE_BYTES   (PEXEC_DRIVE_USABLE_SIZE_SECTORS * 512)

//---------------------------------------

class TranslatedDisk
{
public:
    static void cutNamesTo83(std::string &path);                  // like TOS: each name in a '/' separated path cut to 8.3
    static bool tosAttribsMatch(uint8_t itemAttribs, uint8_t findAttribs);    // would TOS Fsfirst() return this item?
    TranslatedDisk(AcsiDataTrans *dt, THwConfig* hwConfig);
    virtual ~TranslatedDisk();

    void setMac(uint8_t* mac);

    void loadSettings(void);
    void findAttachedDisks(void);

    void processCommand(uint8_t *cmd);
    void resetClientState(void);        // call when a new client connects - drop state of the previous one

    bool hostDirExists(const std::string &hostPath);    // exists and is a dir (case insensitive too)
    bool hostPathExists(std::string &hostPath, bool alsoCheckCaseInsensitive = false);
    bool hostPathExists_caseInsensitive(std::string hostPath, std::string &justPath, std::string &originalFileName, std::string &foundFileName);

    static void pathSeparatorAtariToHost(std::string &path);

    bool createFullAtariPathAndFullHostPath(const std::string &inPartialAtariPath, std::string &outFullAtariPath, int &outAtariDriveIndex, std::string &outFullHostPath, bool &waitingForMount, bool* isInArchive=NULL);
    void createFullHostPath(const std::string &inFullAtariPath, int inAtariDriveIndex, std::string &outFullHostPath);

    // config drive is served straight from where it's installed / built - the ST can read it, but not change it
    bool isReadOnlyDrive(int driveIndex) const;
    bool isOnReadOnlyDrive(const std::string &hostPath) const;
    static bool isConfigDriveInf(const std::string &fullAtariPath);   // \DESKTOP.INF or \NEWDESK.INF - generated, served from CONFIG_DRIVE_INF_DIR

    // for status report
    bool driveIsEnabled(int driveIndex);
    void driveGetReport(int driveIndex, std::string &reportString);
	const char * driveGetHostPath(int driveIndex) const {
        if(driveIndex < 0 || driveIndex >= MAX_DRIVES) return NULL;
		if(!conf[driveIndex].enabled) return NULL;
		return conf[driveIndex].hostRootPath.c_str();
	}

private:
    uint8_t mac[6];
    AcsiDataTrans *dataTrans;
    THwConfig* hwConfig;

    uint8_t            *dataBuffer;
    uint8_t            *dataBuffer2;

    TranslatedConf  conf[MAX_DRIVES];       // 16 possible TOS drives
    char            currentDriveLetter;
    uint8_t         currentDriveIndex;

    uint8_t         configDriveIndex;
    char            configDriveLetter;

    TranslatedFiles files[MAX_FILES];       // open files

    // current drive + current path of each drive, stored per device (MAC) in DATA_DIR - so a restarted ce_cores
    // (or a reconnected device) continues where the ST is, instead of on A:\ while CE_DD still thinks it's on e.g. O:\TESTS
    std::string savedClientState;           // what is in the file now - don't rewrite it when nothing changed
    std::string clientStateFilePath(void);
    std::string clientStateToString(void);
    void saveClientState(void);
    void loadClientState(void);
    void resetDriveAndPaths(void);

    char asciiAtariToPc[256];

	TFindStorage tempFindStorage;
    TFindStorage *findStorages[MAX_FIND_STORAGES];

    uint16_t getDrivesBitmap(void);
    static void removeDoubleDots(std::string &path);
    void storeVolumeLabel(uint32_t dta, int atariDriveIndex);
    // TOS 4 (GEMDOS 0.30, Falcon) returns other error codes than TOS 1.04 - 3.06 in some cases - return those then
    bool isTos4(void) const { return hwConfig && (hwConfig->tosVersion >> 8) == 4; }
    bool parentDirExists(const std::string &hostPath);
    bool findFirstMatchingFile(const std::string &fullAtariPath, int atariDriveIndex, std::string &hostPath);
    static void pathSeparatorHostToAtari(std::string &path);
    static char toUpperCase(char a);
    static bool isValidDriveLetter(char a);
    static bool pathContainsWildCards(const char *path);
    static int  deleteDirectoryPlain(const char *path);

    void onGetConfig(uint8_t *cmd);
    void onSetBootDrive(uint8_t *cmd);  // CE_DD: remember the boot drive chosen by the user
    void getIpAdds(uint8_t *bfr);

    // path functions
    void onDsetdrv(uint8_t *cmd);
    void onDgetdrv(uint8_t *cmd);
    void onDsetpath(uint8_t *cmd);
    void onDgetpath(uint8_t *cmd);

    // directory & file search
//  void onFsetdta(uint8_t *cmd);                    // this function needs to be handled on ST only
//  void onFgetdta(uint8_t *cmd);                    // this function needs to be handled on ST only
    void onFsfirst(uint8_t *cmd);
    void onFsnext(uint8_t *cmd);
    // helper function, not called from ST directly; hideMissingTools: the config drive's root - leave out the programs
    // whose host side isn't there (HostTools)
    bool buildGemdosFindstorageData(TFindStorage& fs, const std::string& hostSearchString, uint8_t findAttribs, bool isRootDir, bool isInArchive, bool hideMissingTools = false);
    void diskItemToAtariFindStorageItem(DiskItem& di, uint8_t* buf, bool isInArchive);

    // file and directory manipulation
    void onDfree(uint8_t *cmd);
    void onDcreate(uint8_t *cmd);
    void onDdelete(uint8_t *cmd);
    void onFrename(uint8_t *cmd);
    void onFdelete(uint8_t *cmd);
    void onFattrib(uint8_t *cmd);

    // file content functions -- need file handle
    void onFcreate(uint8_t *cmd);
    void onFopen(uint8_t *cmd);
    void onFclose(uint8_t *cmd);
    void onFdatime(uint8_t *cmd);
    void onFread(uint8_t *cmd);
    void onFwrite(uint8_t *cmd);
    void onFseek(uint8_t *cmd);

    // Pexec() handling
    void onPexec(uint8_t *cmd);

    // custom functions, which are not translated gemdos functions, but needed to do some other work
    void onInitialize(void);            // this method is called on the startup of CosmosEx translated disk driver
    void onFtell(uint8_t *cmd);            // this is needed after Fseek
    void onRWDataCount(uint8_t *cmd);      // when Fread / Fwrite doesn't process all the data, this returns the count of processed data
    void onFsnext_last(uint8_t *cmd);      // after last Fsnext() call this to release the findStorage
    void onGetFileGroup(uint8_t *cmd);              // lowest handle open on the same host file - CE_DD keeps such handles coherent
    void getByteCountToEndOfFile(uint8_t *cmd);    // should be used with Fread() to know the exact count of bytes to the end of file, so the memory after the last valid byte won't get corrupted

    // BIOS functions we need to support
    void onDrvMap(uint8_t *cmd);
    void onMediach(uint8_t *cmd);
    void onGetbpb(uint8_t *cmd);

	// other functions
	void onGetMounts(uint8_t *cmd);
    void onStLog(uint8_t *cmd);
    void onStHttp(uint8_t *cmd);
    void onTestRead(uint8_t *cmd);
    void onTestWrite(uint8_t *cmd);
    void onTestGetACSIids(uint8_t *cmd);

    void onSetACSIids(uint8_t *cmd);
    int  findCurrentIDforDevType(int devType, AcsiIDinfo *aii);

    void getScreenShotConfig(uint8_t *cmd);

    // helper functions
    int findEmptyFileSlot(void);
    int findFileHandleSlot(int atariHandle);

    void closeFileByIndex(int index);
    void markOpenFilesDeleted(const struct stat &st);              // TOS 1.04 - 3.06: their Fclose() will be EINTRN
    void fileOpened(int index, FILE *f, const std::string &hostPath);  // store the new open file, remember its time
    void fileWritten(int index);                                       // after host write: flush, drop other handles' stdio buffers
    bool sameHostFile(int index1, int index2);
    static std::string expandStarToQuestionMarks(const std::string &name);   // 'STAR*.TXT' -> 'STAR????.TXT' (8.3 fields)
    void closeAllFiles(void);

    const char *functionCodeToName(int code);
    void atariFindAttribsToString(uint8_t attr, std::string &out);
    bool isRootDir(std::string hostPath);

    void initAsciiTranslationTable(void);
    void convertAtariASCIItoPc(char *path);

    uint32_t getByteCountToEOF(FILE *f);

    int  driveLetterToDriveIndex(char pathDriveLetter);

    bool createFullAtariPath(std::string inPartialAtariPath, std::string &outFullAtariPath, int &outAtariDriveIndex);
    void checkPathForArchiveAndRequestMountIfNeeded(const std::string& outFullHostPath, bool &waitingForMount, std::vector<std::string>* pSymlinksApplied, bool* isInArchive);

    //-----------------------------------
    // helpers for find storage
    void initFindStorages(void);
    void clearFindStorages(void);
    void destroyFindStorages(void);

    int  getEmptyFindStorageIndex(void);
    int  getFindStorageIndexByDta(uint32_t dta);

    //-----------------------------------
    // helpers for Pexec()
    void onPexec_createImage(uint8_t *cmd);
    bool createImage(std::string &fullAtariPath, FILE *f, int fileSizeBytes, uint16_t atariTime, uint16_t atariDate);
    void createDirEntry(bool isRoot, bool isDir, uint16_t date, uint16_t time, uint32_t fileSize, const char *dirEntryName, int sectorNoAbs, int sectorNoRel);
    void storeDirEntry(uint8_t *pEntry, const char *dirEntryName, bool isDir, uint16_t time, uint16_t date, uint16_t startingSector, uint32_t entrySizeBytes);
    void storeFatChain(uint8_t *pbFat, uint16_t sectorStart, uint16_t sectorEnd);
    void storeIntelWord (uint8_t *p,  uint16_t a);
    void storeIntelDword(uint8_t *p, uint32_t a);

    void onPexec_getBpb(uint8_t *cmd);
    void onPexec_readSector(uint8_t *cmd);
    void onPexec_writeSector(uint8_t *cmd);

    uint16_t prgSectorStart;
    uint16_t prgSectorEnd;
    int  pexecDriveIndex;

    std::string pexecPrgPath;
    std::string pexecPrgFilename;
    std::string pexecFakeRootPath;

    uint8_t *pexecImage;
    //-----------------------------------
    // other ACSI command helpers
    ConfigService*          configService;
    ScreencastService*      screencastService;
    DateAcsiCommand*        dateAcsiCommand;
    ScreencastAcsiCommand*  screencastAcsiCommand;
};

#endif
