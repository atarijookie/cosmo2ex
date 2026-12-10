// vim: shiftwidth=4 softtabstop=4 tabstop=4 expandtab
#include <algorithm>
#include <string>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/types.h>
#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <utime.h>
#include <errno.h>

#include "../../misc/global.h"
#include "../../misc/debug.h"
#include "../../misc/settings.h"
#include "../../misc/utils.h"
#include "../../misc/connecteddevices.h"
#include "../acsidatatrans.h"
#include "../acsicommand/screencastacsicommand.h"
#include "../acsicommand/dateacsicommand.h"
#include "translateddisk.h"
#include "translatedhelper.h"
#include "gemdos.h"
#include "gemdos_errno.h"
#include "desktopcreator.h"
#include "../../../libdospath/libdospath.h"

extern InterProcessEvents events;

TranslatedDisk::TranslatedDisk(AcsiDataTrans *dt, THwConfig* hwConfig)
{
    dataTrans = dt;
    this->hwConfig = hwConfig;
    memset(mac, 0, 6);

    dataBuffer  = new uint8_t[ACSI_BUFFER_SIZE];
    dataBuffer2 = new uint8_t[ACSI_BUFFER_SIZE];

    pexecImage  = new uint8_t[PEXEC_DRIVE_SIZE_BYTES];
    memset(pexecImage, 0, PEXEC_DRIVE_SIZE_BYTES);


    prgSectorStart  = 0;
    prgSectorEnd    = PEXEC_DRIVE_SIZE_SECTORS;
    pexecDriveIndex = -1;

    for(int i=0; i<MAX_DRIVES; i++) {       // A and B are never set by findAttachedDisks(), so init all drives here
        conf[i].enabled         = false;
        conf[i].mediaChanged    = false;
    }

    currentDriveIndex   = 0;                // start on A: (floppy, not ours) until ST calls Dsetdrv() / Dsetpath()
    currentDriveLetter  = 'A';

    for(int i=0; i<MAX_FILES; i++) {        // initialize host file structures
        files[i].hostHandle     = NULL;
        files[i].atariHandle    = EIHNDL;
        files[i].hostPath       = "";
        files[i].written        = false;
        files[i].deleted        = false;
        files[i].keepTime       = 0;
    }

    loadSettings();

    findAttachedDisks();                // find all the currently mounted disks
    initFindStorages();

    //ACSI command "date"
    dateAcsiCommand         = new DateAcsiCommand(dataTrans);

    //ACSI commands "screencast"
    screencastAcsiCommand = new ScreencastAcsiCommand(dataTrans);

    initAsciiTranslationTable();
}

TranslatedDisk::~TranslatedDisk()
{
    delete dateAcsiCommand;
    delete screencastAcsiCommand;

    delete []dataBuffer;
    delete []dataBuffer2;

    delete []pexecImage;

    destroyFindStorages();
}

void TranslatedDisk::setMac(uint8_t* mac)
{
    if(memcmp(mac, this->mac, 6) != 0) {    // mac changed?
        memcpy(this->mac, mac, 6);
        loadSettings();
        findAttachedDisks();
        loadClientState();                  // same device as before ce_cores restart / reconnect? continue on its drive & paths
    }
}

void TranslatedDisk::loadSettings(void)
{
    Settings s(mac);
    configDriveLetter = s.getChar("DRIVELETTER_CONFDRIVE", 'C');
    configDriveIndex = configDriveLetter - 65;
}

void TranslatedDisk::findAttachedDisks(void)
{
    logHdd(LOG_DEBUG, "TranslatedDisk::findAttachedDisks starting");

    Settings s(mac);

    for(int i=2; i<MAX_DRIVES; i++) {               // go through all the possible drives
        char driveLetter = ((char) (65 + i));
        std::string settingPath = std::string("PATH_GEM_") + driveLetter;   // create a setting name, under which the path to translated drive i is stored
        std::string drivePath = s.getPath(settingPath.c_str(), "");            // get the setting value

        // is this the config drive?
        if(configDriveIndex == i) {
            std::string diskLabel = std::string("Config Drive ") + driveLetter;

            // fill in device info accordingly
            conf[i].enabled = true;
            conf[i].hostRootPath = CONFIG_DRIVE_PATH;
            conf[i].currentAtariPath = HOSTPATH_SEPAR_STRING;
            conf[i].mediaChanged = true;
            conf[i].label = diskLabel;              // store disk description

            logHdd(LOG_DEBUG, "TranslatedDisk::findAttachedDisks: [%d] %c: -> %s", i, driveLetter, conf[i].hostRootPath.c_str());
            continue;
        }

        if(drivePath.length() == 0 || !Utils::dirExists(drivePath)) {          // dir doesn't exist? skip rest
            conf[i].enabled = false;                // not enabled
            continue;
        }

        std::string diskLabel = std::string("Atari Drive ") + driveLetter;

        // fill in device info accordingly
        conf[i].enabled = true;
        conf[i].hostRootPath = drivePath;
        conf[i].currentAtariPath = HOSTPATH_SEPAR_STRING;
        conf[i].mediaChanged = true;
        conf[i].label = diskLabel;              // store disk description

        logHdd(LOG_DEBUG, "TranslatedDisk::findAttachedDisks: [%d] %c: -> %s", i, driveLetter, conf[i].hostRootPath.c_str());
    }
}

void TranslatedDisk::processCommand(uint8_t *cmd)
{
    if(dataTrans == 0 ) {
        logHdd(LOG_ERROR, "processCommand was called without valid dataTrans!");
        return;
    }

    dataTrans->clear();                 // clean data transporter before handling

    if(cmd[1] != 'C' || cmd[2] != 'E' || cmd[3] != HOSTMOD_TRANSLATED_DISK) {   // not for us?
        return;
    }

    const char *functionName = functionCodeToName(cmd[4]);
    logHdd(LOG_DEBUG, "TranslatedDisk function - %s (%02x)", functionName, cmd[4]);
    //>dataTrans->dumpDataOnce();

    // now do all the command handling
    switch(cmd[4]) {
        // special CosmosEx commands for this module
        case TRAN_CMD_IDENTIFY:
        dataTrans->addDataBfr("CosmosEx translated disk", 24, true);       // add identity string with padding
        dataTrans->setStatus(E_OK);
        break;

        case TRAN_CMD_GETDATETIME:
        dateAcsiCommand->processCommand(cmd);
        break;

        case TRAN_CMD_SCREENCASTPALETTE:
        case TRAN_CMD_SENDSCREENCAST:
            screencastAcsiCommand->processCommand(cmd);
            break;

        case TRAN_CMD_SCREENSHOT_CONFIG:    getScreenShotConfig(cmd);   break;

        // path functions
        case GEMDOS_Dsetdrv:        onDsetdrv(cmd);     break;
        case GEMDOS_Dgetdrv:        onDgetdrv(cmd);     break;
        case GEMDOS_Dsetpath:       onDsetpath(cmd);    break;
        case GEMDOS_Dgetpath:       onDgetpath(cmd);    break;

        // directory & file search
//      case GEMDOS_Fsetdta:        onFsetdta(cmd);     break;        // this function needs to be handled on ST only
//      case GEMDOS_Fgetdta:        onFgetdta(cmd);     break;        // this function needs to be handled on ST only
        case GEMDOS_Fsfirst:        onFsfirst(cmd);     break;
        case GEMDOS_Fsnext:         onFsnext(cmd);      break;

        // file and directory manipulation
        case GEMDOS_Dfree:          onDfree(cmd);       break;
        case GEMDOS_Dcreate:        onDcreate(cmd);     break;
        case GEMDOS_Ddelete:        onDdelete(cmd);     break;
        case GEMDOS_Frename:        onFrename(cmd);     break;
        case GEMDOS_Fdatime:        onFdatime(cmd);     break;
        case GEMDOS_Fdelete:        onFdelete(cmd);     break;
        case GEMDOS_Fattrib:        onFattrib(cmd);     break;

        // file content functions
        case GEMDOS_Fcreate:        onFcreate(cmd);     break;
        case GEMDOS_Fopen:          onFopen(cmd);       break;
        case GEMDOS_Fclose:         onFclose(cmd);      break;
        case GEMDOS_Fread:          onFread(cmd);       break;
        case GEMDOS_Fwrite:         onFwrite(cmd);      break;
        case GEMDOS_Fseek:          onFseek(cmd);       break;

        // Pexec() related stuff
        case GEMDOS_Pexec:          onPexec(cmd);       break;

        // custom functions, which are not translated gemdos functions, but needed to do some other work
        case GD_CUSTOM_initialize:      onInitialize();                 break;
        case GD_CUSTOM_getConfig:       onGetConfig(cmd);               break;
        case GD_CUSTOM_ftell:           onFtell(cmd);                   break;
        case GD_CUSTOM_getRWdataCnt:    onRWDataCount(cmd);             break;
        case GD_CUSTOM_Fsnext_last:     onFsnext_last(cmd);             break;
        case GD_CUSTOM_getBytesToEOF:   getByteCountToEndOfFile(cmd);   break;
        case GD_CUSTOM_getFileGroup:    onGetFileGroup(cmd);            break;
        case GD_CUSTOM_setBootDrive:    onSetBootDrive(cmd);            break;

        // BIOS functions we need to support
        case BIOS_Drvmap:               onDrvMap(cmd);                  break;
        case BIOS_Mediach:              onMediach(cmd);                 break;
        case BIOS_Getbpb:               onGetbpb(cmd);                  break;

        // other functions
        case ACC_GET_MOUNTS:            onGetMounts(cmd);               break;
        case ACC_UNMOUNT_DRIVE:                                         break;
        case ST_LOG_TEXT:               onStLog(cmd);                   break;
        case ST_LOG_HTTP:               onStHttp(cmd);                  break;
        case TEST_READ:                 onTestRead(cmd);                break;
        case TEST_WRITE:                onTestWrite(cmd);               break;
        case TEST_GET_ACSI_IDS:         onTestGetACSIids(cmd);          break;
        case TEST_SET_ACSI_ID:          onSetACSIids(cmd);              break;

        // in other cases
        default:                                // in other cases
        dataTrans->setStatus(EINVFN);           // invalid function
        break;
    }

    dataTrans->sendDataAndStatus();     // send all the stuff after handling, if we got any
}

void TranslatedDisk::resetClientState(void)
{
    closeAllFiles();                        // previous client's open files

    tempFindStorage.clear();                // previous client's Fsfirst() / Fsnext() results
    clearFindStorages();

    resetDriveAndPaths();                   // A:, root on every drive - until the client's MAC is known (setMac() loads its saved state)

    for(int i=0; i<MAX_DRIVES; i++) {
        conf[i].mediaChanged     = conf[i].enabled;         // new client should re-read enabled drives
    }

    pexecDriveIndex = -1;                   // no Pexec() image for this client yet

    memset(mac, 0, 6);                      // MAC of this client not known yet - setMac() with its MAC will (re)load its settings and saved state
    savedClientState.clear();
}

void TranslatedDisk::resetDriveAndPaths(void)
{
    currentDriveIndex   = 0;                // start on A: (floppy, not ours) until ST calls Dsetdrv() / Dsetpath()
    currentDriveLetter  = 'A';

    for(int i=0; i<MAX_DRIVES; i++) {
        conf[i].currentAtariPath = HOSTPATH_SEPAR_STRING;   // back to root on every drive
    }
}

std::string TranslatedDisk::clientStateFilePath(void)
{
    static const uint8_t noMac[6] = {0};

    if(memcmp(mac, noMac, 6) == 0) {        // don't know which device this is? nowhere to store it
        return "";
    }

    std::string dir = Utils::dotEnvValue("DATA_DIR", "", false);

    if(dir.empty()) {
        return "";
    }

    char name[64];
    snprintf(name, sizeof(name), "translated_state_%02X%02X%02X%02X%02X%02X.txt", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return Utils::mergeHostPaths2(dir, name);
}

std::string TranslatedDisk::clientStateToString(void)
{
    // lines: 'drive <index>', then 'path <index> <full atari path with host separators>' for each drive not in root
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "drive %d\n", currentDriveIndex);
    std::string state = tmp;

    if(hwConfig && hwConfig->tosVersion) {          // some error codes depend on it (see isTos4())
        snprintf(tmp, sizeof(tmp), "tos %x\n", hwConfig->tosVersion);
        state += tmp;
    }

    for(int i=2; i<MAX_DRIVES; i++) {
        if(!conf[i].enabled || conf[i].currentAtariPath.empty() || conf[i].currentAtariPath == HOSTPATH_SEPAR_STRING) {
            continue;
        }

        snprintf(tmp, sizeof(tmp), "path %d ", i);
        state += tmp + conf[i].currentAtariPath + "\n";
    }

    return state;
}

void TranslatedDisk::saveClientState(void)
{
    std::string path = clientStateFilePath();

    if(path.empty()) {
        return;
    }

    std::string state = clientStateToString();

    if(state == savedClientState) {         // nothing changed? don't write (Dsetpath() is called often by the desktop)
        return;
    }

    std::string tmpPath = path + ".tmp";    // write + rename - a crash while writing won't leave a half-written state
    FILE *f = fopen(tmpPath.c_str(), "w");

    if(!f) {
        logHdd(LOG_ERROR, "TranslatedDisk::saveClientState - failed to open %s - %s", tmpPath.c_str(), strerror(errno));
        return;
    }

    bool ok = (fwrite(state.data(), 1, state.size(), f) == state.size());
    ok = (fclose(f) == 0) && ok;

    if(!ok || rename(tmpPath.c_str(), path.c_str()) != 0) {
        logHdd(LOG_ERROR, "TranslatedDisk::saveClientState - failed to write %s - %s", path.c_str(), strerror(errno));
        unlink(tmpPath.c_str());
        return;
    }

    savedClientState = state;
}

void TranslatedDisk::loadClientState(void)
{
    std::string path = clientStateFilePath();
    FILE *f = path.empty() ? NULL : fopen(path.c_str(), "r");

    if(!f) {                                // no saved state - stay on A: and roots
        return;
    }

    char line[1024];
    while(fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;

        int drive = -1, pos = 0;

        if(sscanf(line, "drive %d", &drive) == 1) {
            if(drive >= 0 && drive < MAX_DRIVES) {      // floppies too - ST might be on A: now
                currentDriveIndex   = drive;
                currentDriveLetter  = 'A' + drive;
            }
            continue;
        }

        unsigned int tos = 0;
        if(sscanf(line, "tos %x", &tos) == 1) {
            if(hwConfig && hwConfig->tosVersion == 0) {   // CE_DD tells it on ST boot - this is for ce_cores restarts
                hwConfig->tosVersion = (uint16_t) tos;
            }
            continue;
        }

        if(sscanf(line, "path %d %n", &drive, &pos) == 1 && pos > 0) {
            if(drive < 2 || drive >= MAX_DRIVES || !conf[drive].enabled) {     // drive not translated (anymore)? stay in root
                continue;
            }

            std::string atariPath = line + pos;
            std::string hostPath;
            createFullHostPath(atariPath, drive, hostPath);

            if(hostPathExists(hostPath, true)) {        // dir still there? continue in it
                conf[drive].currentAtariPath = atariPath;
            }
        }
    }

    fclose(f);

    savedClientState = clientStateToString();       // what we use now - dropped paths get removed from the file with the next change

    logHdd(LOG_DEBUG, "TranslatedDisk::loadClientState - restored from %s: current drive %c:, current path there: %s", path.c_str(),
        currentDriveLetter, conf[currentDriveIndex].currentAtariPath.c_str());
}

void TranslatedDisk::onGetMounts(uint8_t *cmd)
{
    char tmp[256];
    std::string mounts;
    const char *mountStr;

    for(int i=2; i<MAX_DRIVES; i++) {       // create enabled drive bits
        if(conf[i].enabled) {
            mountStr = "drive";
            if(i == configDriveIndex) {    // for config drive
                mountStr = "config drive";
            } else {                                    // for other drives - USB Drive
                mountStr = "drive";
            }
        } else {        // not enabled drive - empty type
            mountStr = "";
        }

        if(conf[i].enabled) {
            if(conf[i].label.empty()) {             // no label directly in this drive? don't show it
                snprintf(tmp, sizeof(tmp), "%c: %s\n", ('A' + i), mountStr);
            } else {                                // got label from this drive? use it
                snprintf(tmp, sizeof(tmp), "%c: %s (%s)\n", ('A' + i), conf[i].label.c_str(), mountStr);
            }
        } else {
            snprintf(tmp, sizeof(tmp), "%c:\n", ('A' + i));
        }

        mounts += tmp;
    }

    dataTrans->addDataCString(mounts.c_str(), true);
    dataTrans->setStatus(E_OK);
}

uint16_t TranslatedDisk::getDrivesBitmap(void)
{
    uint16_t drives = 0;

    for(int i=0; i<MAX_DRIVES; i++) {       // create enabled drive bits
        if(i == 0 || i == 1) {              // A and B enabled by default
            drives |= (1 << i);
        }

        if(conf[i].enabled) {
            drives |= (1 << i);             // set the bit
        }
    }

    return drives;
}

void TranslatedDisk::closeAllFiles(void)
{
    for(int i=0; i<MAX_FILES; i++) {        // close all open files
        if(files[i].hostHandle == NULL) {   // if file is not open, skip it
            continue;
        }

        closeFileByIndex(i);
    }
}

void TranslatedDisk::fileOpened(int index, FILE *f, const std::string &hostPath)
{
    files[index].hostHandle     = f;
    files[index].atariHandle    = index;                            // handles 0 - 5 are reserved on Atari
    files[index].hostPath       = hostPath;
    files[index].written        = false;
    files[index].deleted        = false;

    struct stat st;
    files[index].keepTime = (fstat(fileno(f), &st) == 0) ? st.st_mtime : time(NULL);
}

void TranslatedDisk::fileWritten(int index)
{
    if(!isTos4()) {                     // TOS 1.04 - 3.06 keep the file date on write (keepTime), TOS 4 updates it like the host
        files[index].written = true;
    }
    fflush(files[index].hostHandle);                                // other handles of this file must see the data now

    for(int i=0; i<MAX_FILES; i++) {                                // other handles of the same file - their stdio read buffers are stale
        if(i != index && files[i].hostHandle != NULL && sameHostFile(i, index)) {
            fseek(files[i].hostHandle, ftell(files[i].hostHandle), SEEK_SET);  // seek drops the buffered data
        }
    }
}

void TranslatedDisk::markOpenFilesDeleted(const struct stat &st)
{
    for(int i=0; i<MAX_FILES; i++) {
        struct stat stOpen;
        if(files[i].hostHandle != NULL && fstat(fileno(files[i].hostHandle), &stOpen) == 0 &&
           stOpen.st_dev == st.st_dev && stOpen.st_ino == st.st_ino) {
            files[i].deleted = true;
        }
    }
}

bool TranslatedDisk::sameHostFile(int index1, int index2)
{
    struct stat st1, st2;

    if(fstat(fileno(files[index1].hostHandle), &st1) != 0 || fstat(fileno(files[index2].hostHandle), &st2) != 0) {
        return files[index1].hostPath == files[index2].hostPath;
    }

    return st1.st_dev == st2.st_dev && st1.st_ino == st2.st_ino;
}

void TranslatedDisk::closeFileByIndex(int index)
{
    if(index < 0 || index >= MAX_FILES) {
        return;
    }

    if(files[index].hostHandle != NULL) {   // if file is open, close it
        fclose(files[index].hostHandle);

        if(files[index].written && !files[index].deleted) {    // like TOS: writing doesn't change the file date (see TranslatedFiles::keepTime)
            utimbuf ut;
            ut.actime   = files[index].keepTime;
            ut.modtime  = files[index].keepTime;
            utime(files[index].hostPath.c_str(), &ut);
        }
    }
    files[index].written        = false;
    files[index].deleted        = false;

    // now init the vars
    files[index].hostHandle     = NULL;
    files[index].atariHandle    = EIHNDL;
    files[index].hostPath       = "";
}

void TranslatedDisk::onInitialize(void)     // this method is called on the startup of CosmosEx translated disk driver
{
    closeAllFiles();

    resetDriveAndPaths();                       // ST was just reset - TOS is on root everywhere, CE_DD will Dsetdrv() the boot drive
    saveClientState();                          // don't restore the pre-reset drive & paths after a ce_cores restart

    tempFindStorage.clear();
    clearFindStorages();

    uint32_t res;
    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onInitialize - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    // get the current machine info and generate DESKTOP.INF file
    uint16_t tosVersion, curRes, drives;

    tosVersion  = Utils::getWord(dataBuffer + 0);           // 0, 1: TOS version
    curRes      = Utils::getWord(dataBuffer + 2);           // 2, 3: current screen resolution
    drives      = Utils::getWord(dataBuffer + 4);           // 4, 5: current TOS drives present

    logHdd(LOG_DEBUG, "tosVersion: %x, drives: %04x", tosVersion, drives);

    //------------------------------------
    // depending on TOS major version determine the machine, on which this SCSI device is used, and limit the available SCSI IDs depending on that
    uint8_t tosVersionMajor = tosVersion >> 8;

    if(tosVersionMajor == 3) {                                  // TOS 3 == TT
        hwConfig->scsiMachine = SCSI_MACHINE_TT;
    } else if(tosVersionMajor == 4) {                           // TOS 4 == Falcon
        hwConfig->scsiMachine = SCSI_MACHINE_FALCON;
    } else {                                                    // other TOSes - probably not SCSI
        hwConfig->scsiMachine = SCSI_MACHINE_UNKNOWN;
    }

    hwConfig->tosVersion = tosVersion;
    saveClientState();                          // with the TOS version - see isTos4()

    //------------------------------------

    uint16_t translatedDrives = getDrivesBitmap();          // get bitmap of all translated drives we got

    DesktopConfig dc;
    dc.tosVersion        = tosVersion;                   // TOS version as reported in TOS
    dc.currentResolution = curRes;                       // screen resolution as reported by Getrez()
    dc.drivesAll         = drives | translatedDrives;    // all drives = drives reported by Drvmap() + all translated drives
    dc.translatedDrives  = translatedDrives;             // just translated drives
    dc.configDrive       = configDriveIndex;             // index of config drive

    Settings s(mac);
    dc.settingsResolution   = s.getInt("SCREEN_RESOLUTION", 1);
    for(int i = 2; i < MAX_DRIVES; i++) {
        dc.label[i] = conf[i].label;
    }

    DesktopCreator::createToFile(&dc);                  // create the DESKTOP.INF / NEWDESK.INF file

    dataTrans->setStatus(E_OK);
}

void TranslatedDisk::onGetConfig(uint8_t *cmd)
{
    // 1st uint16_t (bytes 0, 1) - bitmap of CosmosEx translated drives
    uint16_t drives = getDrivesBitmap();
    dataTrans->addDataWord(drives);                             // drive bits first

    // bytes 2,3,4 -- drive letters assignment
    dataTrans->addDataByte(2);                  // first translated drive
    dataTrans->addDataByte(0);                  // shared drive
    dataTrans->addDataByte(configDriveIndex);   // config drive

    //------------------
    // this can be used to set the right date and time on ST
    Settings s(mac);
    bool    setDateTime;
    float   utcOffset;
    setDateTime = s.getBool ("TIME_SET",        true);
    utcOffset   = s.getFloat("TIME_UTC_OFFSET", 0);

    int iUtcOffset = (int) (utcOffset * 10.0);

    time_t timenow      = time(NULL);                           // get time -- the UTC offset / timezone will be applied in localtime()
    struct tm loctime;

    if(localtime_r(&timenow, &loctime) == NULL || (loctime.tm_year + 1900) < 2014) { // failed to convert, or the retrieved date/time seems to be wrong (too old), clear it and don't set it!
        memset(&loctime, 0, sizeof(tm));
        setDateTime = false;
    }

    dataTrans->addDataByte(setDateTime);                        // byte 5 - if should set date/time on ST or not
    dataTrans->addDataByte(iUtcOffset);                         // byte 6 - UTC offset: +- hours * 10 (+3.5 will be +35, -3.5 will be -35)

    int year = loctime.tm_year + 1900;
    int month = loctime.tm_mon + 1;
    int day = loctime.tm_mday;
    int hour = loctime.tm_hour;
    int minute = loctime.tm_min;
    int second = loctime.tm_sec;

    dataTrans->addDataWord(year);                   // bytes 7, 8 - year
    dataTrans->addDataByte(month);                  // byte 9     - month
    dataTrans->addDataByte(day);                    // byte 10    - day

    dataTrans->addDataByte(hour);                   // byte 11 - hours
    dataTrans->addDataByte(minute);                 // byte 12 - minutes
    dataTrans->addDataByte(second);                 // byte 13 - seconds

    logHdd(LOG_DEBUG, "onGetConfig - setDateTime: %d, utcOffset: %.1f", (int) setDateTime, (float) utcOffset);
    logHdd(LOG_DEBUG, "onGetConfig - date: %04d-%02d-%02d, time: %02d:%02d:%02d", year, month, day, hour, minute, second);
    //------------------
    // now get and send the IP addresses of eth0 and wlan0 (at +0 is eth0, at +5 is wlan)
    uint8_t tmp[10];
    Utils::getIpAdds(tmp);

    dataTrans->addDataBfr(tmp, 10, false);                      // store it to buffer - bytes 14 to 23 (byte 14 is eth0_enabled, byte 19 is wlan0_enabled)
    //------------------
    // send screencast skip frames - the setting is in frames per second (set via web), the driver wants VBLs between frames (50 Hz VBL)
    int frameSkip = ScreencastAcsiCommand::frameSkipForFps(s.getInt("SCREENCAST_FPS", SCREENCAST_FPS_DEFAULT));
    dataTrans->addDataByte(frameSkip);                          // byte 24 - frame skip for screencast (older CE_CAST.PRG)

    dataTrans->addDataWord(TRANSLATEDDISK_VERSION);             // byte 25 & 26 - version of translated disk interface / protocol -- driver will check this, and will refuse to work in cases of mismatch
    //-----------------
    std::string macStr = ConnectedDevices::macToString(mac);
    uint8_t reqs = deviceRequestPeek(macStr);
    dataTrans->addDataByte(events.screenShotVblEnabled);        // byte 27: enable screenshot VBL?
    dataTrans->addDataByte((reqs & DEVREQ_SCREENSHOT) != 0);    // byte 28: take screenshot? - only for older CE_DD, which read it on start;
                                                                // not cleared here, getScreenShotConfig() hands it to CE_DD VBL
    // CE_DD is just starting, so the ST has already been reset (keys, button, power) - a reset request still waiting
    // from before would reset it once more, drop it
    if(deviceRequestTake(macStr, DEVREQ_RESET_ANY)) {
        logHdd(LOG_INFO, "onGetConfig - CE_DD started, dropping the waiting reset request");
    }
    int bootDrive = s.getInt("BOOT_DRIVE", -1);                 // the last boot drive the user chose in CE_DD
    dataTrans->addDataByte((bootDrive >= 0 && bootDrive < 16) ? ('A' + bootDrive) : 0);    // byte 29: 'A' - 'P', 0: none
    //-----------------
    logHdd(LOG_DEBUG, "onGetConfig - frameSkip: %d, TRANSLATEDDISK_VERSION: 0x%04X, screenShotVblEnabled: %d, doScreenShot: %d",
        frameSkip, TRANSLATEDDISK_VERSION, (int) events.screenShotVblEnabled, (int) ((reqs & DEVREQ_SCREENSHOT) != 0));

    dataTrans->padDataToMul16();                                // pad to multiple of 16
    dataTrans->setStatus(E_OK);
}

// CE_DD: the user pressed a drive letter after CE_DD was loaded - remember it for this device (getConfig byte 29)
void TranslatedDisk::onSetBootDrive(uint8_t *cmd)
{
    int drive = cmd[5];                                         // 0 = A: .. 15 = P:, anything else: forget it

    Settings s(mac);
    s.setInt("BOOT_DRIVE", (drive < 16) ? drive : -1);

    logHdd(LOG_DEBUG, "onSetBootDrive - %c:", (drive < 16) ? ('A' + drive) : '-');
    dataTrans->setStatus(E_OK);
}

bool TranslatedDisk::hostPathExists(std::string &hostPath, bool alsoCheckCaseInsensitive)
{
    // now check if it exists
    int res = access(hostPath.c_str(), F_OK);

    if(res != -1) {             // if it's not this error, then the file exists
        logHdd(LOG_DEBUG, "TranslatedDisk::hostPathExists( %s ) == TRUE (file / dir exists)", hostPath.c_str());
        return true;
    }

    // if file / dir not found

    if(alsoCheckCaseInsensitive) {  // should also check case insensitive?
        std::string justPath, originalFileName, foundFileName;

        if(hostPathExists_caseInsensitive(hostPath, justPath, originalFileName, foundFileName)) { // if found this file with case insensitive search
            // update dir translator: replace originalFileName with foundFileName
            ldp_updateFileName(justPath, originalFileName, foundFileName);

            hostPath = justPath;    // justPath to hostPath, and we'll merge in new file name in the next step
            Utils::mergeHostPaths(hostPath, foundFileName);     // now the hostPath should contain newly found file
            return true;            // found this file, case insensitive
        }
    }

    // if got here, file / dir not found case sensitive and possibly case insensitive
    logHdd(LOG_DEBUG, "TranslatedDisk::hostPathExists( %s ) == FALSE (file / dir does not exist)", hostPath.c_str());
    return false;
}

bool TranslatedDisk::hostDirExists(const std::string &hostPath)
{
    struct stat st;
    if(stat(hostPath.c_str(), &st) == 0) {
        return S_ISDIR(st.st_mode);
    }

    std::string path = hostPath;                    // maybe in other case (updates the name in libdospath too)
    if(!hostPathExists(path, true)) {
        return false;
    }

    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool TranslatedDisk::parentDirExists(const std::string &hostPath)
{
    std::string path, file;
    Utils::splitFilenameFromPath(hostPath, path, file);
    return path.empty() || hostDirExists(path);
}

bool TranslatedDisk::hostPathExists_caseInsensitive(std::string hostPath, std::string &justPath, std::string &originalFileName, std::string &foundFileName)
{
    // clear path and filename which caller might use for found file
    foundFileName.clear();

    std::string inFileUpperCase;
    Utils::splitFilenameFromPath(hostPath, justPath, originalFileName);     // split hostpath into path and filename

    inFileUpperCase = originalFileName;
    Utils::toUpperCaseString(inFileUpperCase);          // convert the filename to upper case

    // open dir for searching
    DIR *dir = opendir(justPath.c_str());                       // try to open the dir

    if(dir == NULL) {                                           // not found?
        return false;
    }

    bool res = false;                                           // file not found yet
    std::string foundFile;
    while(1) {                                                      // while there are more files, store them
        struct dirent *de = readdir(dir);                           // read the next directory entry

        if(de == NULL) {                                            // no more entries?
            break;
        }

        if(de->d_type != DT_DIR && de->d_type != DT_REG) {          // not  a file, not a directory?
            continue;
        }

        if(strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) { // skip special dirs
            continue;
        }

        foundFile = std::string(de->d_name);            // char * to std::string
        Utils::toUpperCaseString(foundFile);    // found file to upper case

        if(inFileUpperCase.compare(foundFile) == 0) {   // in input upper case file matches this found file
            logHdd(LOG_DEBUG, "TranslatedDisk::hostPathExists_caseInsensitive -- found that input file %s matches file %s", originalFileName.c_str(), de->d_name);

            foundFileName = std::string(de->d_name);    // store matching filename
            res = true;                                 // we found it - success
            break;
        }
    }

    closedir(dir);
    return res;
}

bool TranslatedDisk::createFullAtariPathAndFullHostPath(const std::string &inPartialAtariPath, std::string &outFullAtariPath,
    int &outAtariDriveIndex, std::string &outFullHostPath, bool &waitingForMount, bool* isInArchive)
{
    bool res;

    // initialize variables - in case that anything following fails
    outFullAtariPath    = "";
    outAtariDriveIndex  = -1;
    outFullHostPath     = "";
    waitingForMount     = false;

    // convert partial atari path to full atari path
    res = createFullAtariPath(inPartialAtariPath, outFullAtariPath, outAtariDriveIndex);

    if(!res) {                  // if createFullAtariPath() failed, don't do the rest
        return false;
    }

    // got full atari path, now try to create full host path
    createFullHostPath(outFullAtariPath, outAtariDriveIndex, outFullHostPath);
    return true;
}

bool TranslatedDisk::isReadOnlyDrive(int driveIndex) const
{
    return driveIndex >= 0 && driveIndex == configDriveIndex;
}

bool TranslatedDisk::isOnReadOnlyDrive(const std::string &hostPath) const
{
    if(configDriveIndex >= MAX_DRIVES) {
        return false;
    }

    // in the config drive dir, or one of the generated .INF files shown in its root
    const std::string* roots[] = {&conf[configDriveIndex].hostRootPath, &CONFIG_DRIVE_INF_DIR};

    for(size_t i=0; i<sizeof(roots)/sizeof(roots[0]); i++) {
        std::string root = *roots[i];

        while(root.length() > 1 && root[root.length() - 1] == '/') {   // without trailing separator
            root.resize(root.length() - 1);
        }

        if(root.empty()) {
            continue;
        }

        // same dir, or something inside it - not just the same prefix ('/configdrive2' isn't in '/configdrive')
        if(hostPath.compare(0, root.length(), root) == 0 && (hostPath.length() == root.length() || hostPath[root.length()] == '/')) {
            return true;
        }
    }

    return false;
}

bool TranslatedDisk::isConfigDriveInf(const std::string &fullAtariPath)
{
    std::string upper = fullAtariPath;
    Utils::toUpperCaseString(upper);

    return upper == "/DESKTOP.INF" || upper == "/NEWDESK.INF";     // full Atari path has '/' separators already
}

bool TranslatedDisk::createFullAtariPath(std::string inPartialAtariPath, std::string &outFullAtariPath, int &outAtariDriveIndex)
{
    outAtariDriveIndex = -1;

    //logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - inPartialAtariPath: %s", inPartialAtariPath.c_str());

    pathSeparatorAtariToHost(inPartialAtariPath);
    cutNamesTo83(inPartialAtariPath);                               // 'LONGFILENAME.TEXT' is 'LONGFILE.TEX' on TOS

    //---------------------
    // if it's full path including drive letter, outAtariDriveIndex is in the path
    if(inPartialAtariPath[1] == ':') {
        outAtariDriveIndex = driveLetterToDriveIndex(inPartialAtariPath[0]);   // check if we have this drive or not

        if(outAtariDriveIndex == -1) {
            logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - invalid drive letter '%c' -- %s", inPartialAtariPath[0], inPartialAtariPath.c_str());
            return false;
        }

        std::string rest = inPartialAtariPath.substr(2);                // without drive letter and ':'

        if(rest.empty() || rest[0] != '/') {                            // 'X:NAME' - relative to the current path of X:, like on TOS
            outFullAtariPath = conf[outAtariDriveIndex].currentAtariPath;
            Utils::mergeHostPaths(outFullAtariPath, rest);
        } else {                                                        // 'X:\NAME' - absolute
            outFullAtariPath = rest;
        }

        removeDoubleDots(outFullAtariPath);                            // search for '..' and simplify the path
        logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - with drive letter, absolute path : %s, drive index: %d => %s", inPartialAtariPath.c_str(), outAtariDriveIndex, outFullAtariPath.c_str());
        return true;
    }

    //---------------------
    // if it's a path without drive letter, it's for current drive
    outAtariDriveIndex = currentDriveIndex;

    if(!conf[currentDriveIndex].enabled) {                          // we're trying this on disabled drive?
        logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - the current drive %d is not enabled (not translated drive)", currentDriveIndex);
        return false;
    }

    if(Utils::startsWith(inPartialAtariPath, HOSTPATH_SEPAR_STRING)) {         // starts with backslash? absolute path on current drive
        outFullAtariPath = inPartialAtariPath.substr(1);
        removeDoubleDots(outFullAtariPath);                             // search for '..' and simplify the path

        logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - without drive letter, absolute path : %s => %s ", inPartialAtariPath.c_str(), outFullAtariPath.c_str());
        return true;
    } else {                                                        // starts without backslash? relative path on current drive
        outFullAtariPath = conf[currentDriveIndex].currentAtariPath;
        Utils::mergeHostPaths(outFullAtariPath, inPartialAtariPath);
        removeDoubleDots(outFullAtariPath);                             // search for '..' and simplify the path

        logHdd(LOG_DEBUG, "TranslatedDisk::createFullAtariPath - without drive letter, relative path : %s => %s", inPartialAtariPath.c_str(), outFullAtariPath.c_str());
        return true;
    }
}

int TranslatedDisk::driveLetterToDriveIndex(char pathDriveLetter)
{
    int driveIndex = 0;

    if(!isValidDriveLetter(pathDriveLetter)) {          // not a valid drive letter?
        logHdd(LOG_DEBUG, "TranslatedDisk::createHostPath - invalid drive letter");
        return -1;
    }

    pathDriveLetter = toUpperCase(pathDriveLetter);     // make sure it's upper case
    driveIndex = pathDriveLetter - 'A';                 // calculate drive index

    if(driveIndex < 2) {                                // drive A and B not handled
        logHdd(LOG_DEBUG, "TranslatedDisk::createHostPath - drive A & B not handled");
        return -1;
    }

    if(!conf[driveIndex].enabled) {                     // that drive is not enabled?
        logHdd(LOG_DEBUG, "TranslatedDisk::createHostPath - drive not enabled");
        return -1;
    }

    return driveIndex;
}

void TranslatedDisk::removeDoubleDots(std::string &path)
{
    #define MAX_DIR_NESTING     64

//    logHdd(LOG_DEBUG, "removeDoubleDots before: %s", path.c_str());

    std::string strings[MAX_DIR_NESTING];
    int found = 0, start = 0, pos;

    // first split the string by separator
    while(1) {
        pos = path.find('/', start);

        if(pos == -1) {                             // not found?
            strings[found] = path.substr(start);    // copy in the rest
            found++;
            break;
        }

        strings[found] = path.substr(start, (pos - start));
        found++;

        start = pos + 1;

        if(found >= MAX_DIR_NESTING) {              // sanitize possible overflow
            logHdd(LOG_ERROR, "removeDoubleDots has reached maximum dir nesting level, not removing double dost!");
            break;
        }
    }

    // now remove the double dots and single dots
    for(int i=0; i<found; i++) {            // go forward to find double dot
        if(strings[i] == ".") {             // single dot found?
            strings[i] = "";                // remove it
            continue;
        }

        if(strings[i] == "..") {            // double dot found?
            strings[i] = "";                // remove it

            for(int j=(i-1); j>=0; j--) {       // now go backward to find something what is not empty
                if(strings[j].length() > 0) {   // found something non-empty? remove it
                   strings[j] = "";
                   break;
                }
            }
        }
    }

    // and finally - put the string back together
    std::string final = "";

    for(int i=0; i<found; i++) {
        if(strings[i].length() != 0) {      // not empty string?
            final = final + HOSTPATH_SEPAR_STRING + strings[i];
        }
    }

//    logHdd(LOG_DEBUG, "removeDoubleDots after: %s", final.c_str());
    path = final;
}

// TOS knows only 8.3 names and silently cuts longer ones: 'LONGFILENAME.TXT' -> 'LONGFILE.TXT', 'NAME.TEXT' -> 'NAME.TEX',
// 'A.B.C' -> 'A.B', 'NAME.' -> 'NAME', 'SP CE.TXT' -> 'SP' (a space ends the name). Without this the host created and
// found the long names, which TOS programs then couldn't open by the name they used (they see 'LONGFI~1.TXT').
// Works on a '/' separated path (with or without 'X:' in front), '.' and '..' and wildcards stay.
void TranslatedDisk::cutNamesTo83(std::string &path)
{
    std::string out;
    size_t start = 0;

    if(path.size() >= 2 && path[1] == ':') {                // keep drive letter as it is
        out = path.substr(0, 2);
        start = 2;
    }

    while(start <= path.size()) {
        size_t sep = path.find('/', start);
        std::string part = path.substr(start, (sep == std::string::npos) ? std::string::npos : sep - start);

        if(part != "." && part != "..") {
            size_t space = part.find(' ');
            if(space != std::string::npos) {
                part.resize(space);
            }

            size_t dot = part.find('.');
            std::string name = part.substr(0, dot);
            std::string ext;

            if(dot != std::string::npos) {
                ext = part.substr(dot + 1);
                size_t dot2 = ext.find('.');
                if(dot2 != std::string::npos) {
                    ext.resize(dot2);
                }
            }

            if(name.size() > 8) name.resize(8);
            if(ext.size() > 3)  ext.resize(3);

            part = ext.empty() ? name : (name + "." + ext);
        }

        out += part;

        if(sep == std::string::npos) {
            break;
        }

        out += '/';
        start = sep + 1;
    }

    path = out;
}

// TOS Fsfirst() attribute rules: attribs exactly FA_VOLUME - only the volume label; otherwise normal files (also read
// only and archive ones) are always found, dirs / hidden / system items only when their bit is in the search attribs,
// the label never.
bool TranslatedDisk::tosAttribsMatch(uint8_t itemAttribs, uint8_t findAttribs)
{
    if(findAttribs == FA_VOLUME) {
        return (itemAttribs & FA_VOLUME) != 0;
    }

    if(itemAttribs & FA_VOLUME) {
        return false;
    }

    uint8_t special = itemAttribs & (FA_DIR | FA_HIDDEN | FA_SYSTEM);
    return (special & ~findAttribs) == 0;
}

char TranslatedDisk::toUpperCase(char a)
{
    if(a >= 'a' && a <= 'z') {      // if is lower case
        return (a - 32);
    }

    return a;
}

bool TranslatedDisk::isValidDriveLetter(char a)
{
    if(a >= 'A' && a <= 'P') {
        return true;
    }

    if(a >= 'a' && a <= 'p') {
        return true;
    }

    return false;
}

void TranslatedDisk::pathSeparatorAtariToHost(std::string &path)
{
    int len, i;
    len = path.length();

    for(i = 0; i<len; i++) {
        if(path[i] == ATARIPATH_SEPAR_CHAR) {   // if atari separator
            path[i] = '/';      // change to host separator
        }
    }
}

void TranslatedDisk::pathSeparatorHostToAtari(std::string &path)
{
    int len, i;
    len = path.length();

    for(i = 0; i<len; i++) {
        if(path[i] == '/') {    // if host separator
            path[i] = ATARIPATH_SEPAR_CHAR;      // change to atari separator
        }
    }
}

int TranslatedDisk::deleteDirectoryPlain(const char *path)
{
    // if the dir is empty, it will delete it, otherwise it will fail
    int res = rmdir(path);

    if(res == 0) {              // on success return success
        return E_OK;
    }
    logHdd(LOG_ERROR, "TranslatedDisk::deleteDirectoryPlain rmdir(%s) : %s", path, strerror(errno));
    return EACCDN;
}

bool TranslatedDisk::isRootDir(std::string hostPath)
{
    // remove trailing '/' if needed
    if(hostPath.size() > 0 && hostPath[hostPath.size() - 1] == '/') {
        hostPath.erase(hostPath.size() - 1, 1);
    }

    for(int i=2; i<MAX_DRIVES; i++) {                   // go through all translated drives
        if(!conf[i].enabled) {                          // skip disabled drives
            continue;
        }

        //logHdd(LOG_DEBUG, "TranslatedDisk::isRootDir - %s == %s ?", conf[i].hostRootPath.c_str(), hostPath.c_str());
        if(conf[i].hostRootPath == hostPath) {          // ok, this is root dir!
            logHdd(LOG_DEBUG, "TranslatedDisk::isRootDir - hostPath: %s -- yes, it's a root dir", hostPath.c_str());
            return true;
        }
    }

    logHdd(LOG_DEBUG, "TranslatedDisk::isRootDir - hostPath: %s -- no, it's NOT a root dir", hostPath.c_str());
    return false;                                       // this wasn't found as root dir
}

void TranslatedDisk::initFindStorages(void)             // use once to init it on start
{
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        findStorages[i] = NULL;
    }
}

void TranslatedDisk::clearFindStorages(void)            // use it on ST reset to clear useless find storages, but don't free memory
{
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] != NULL) {
            findStorages[i]->clear();
        }
    }
}

void TranslatedDisk::destroyFindStorages(void)          // use it at the end release all the memory
{
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] != NULL) {
            delete findStorages[i];
            findStorages[i] = NULL;
        }
    }
}

int TranslatedDisk::getEmptyFindStorageIndex(void)
{
    // search allocated findStorages, see if some of them is allocated but not used
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] == NULL) {                           // skip not allocated findStorages
            continue;
        }

        if(findStorages[i]->dta == 0) {                         // found one findStorage, which is not used?
            return i;                                           // return index
        }
    }

    // finished searches (Fsnext ran to the end) are kept - a copy of the DTA made before may still continue - but are
    // the first to be reused
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] != NULL && findStorages[i]->lastUse == 0) {
            findStorages[i]->clear();
            return i;
        }
    }

    // search for first non-allocated findStorage
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] != NULL) {                           // skip the allocated findStorages
            continue;
        }

        findStorages[i] = new TFindStorage();                   // allocated
        return i;                                               // return index
    }

    // All taken. A slot is freed only when its search runs to the end (Fsnext -> ENMFIL), but apps often stop
    // early - e.g. Fsfirst() with an exact name just to see if a file exists - and each DTA address they used kept its
    // slot forever: after 32 of them every Fsfirst() failed with EFILNF. TOS keeps the search state in the DTA, it has
    // no such limit. So reuse the least recently used slot - an app that really continues 32+ searches in parallel
    // is very unlikely.
    int oldest = -1;
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] != NULL && (oldest == -1 || findStorages[i]->lastUse < findStorages[oldest]->lastUse)) {
            oldest = i;
        }
    }

    if(oldest != -1) {
        logHdd(LOG_DEBUG, "TranslatedDisk::getEmptyFindStorageIndex - all taken, reusing the oldest one #%d (DTA %08x)", oldest, findStorages[oldest]->dta);
        findStorages[oldest]->clear();
    }

    return oldest;
}

int TranslatedDisk::getFindStorageIndexByDta(uint32_t dta)         // find the findStorage with the specified DTA
{
    for(int i=0; i<MAX_FIND_STORAGES; i++) {
        if(findStorages[i] == NULL) {                           // skip not allocated findStorages
            continue;
        }

        if(findStorages[i]->dta == dta) {
            return i;                                           // found, return index
        }
    }

    return -1;                                                  // not found, return -1
}

void TranslatedDisk::onStLog(uint8_t *cmd)
{
    uint32_t res;
    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onStLog - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    dataBuffer[511] = 0;                            // make sure the text from ST is terminated

    logHdd(LOG_INFO, "ST log: %s", dataBuffer);     // app explicitly asked for this, show it on default log level
    dataTrans->setStatus(E_OK);
}

//do a simple HTTP GET request - for logging from ST to Http
//ignore result
void TranslatedDisk::onStHttp(uint8_t *cmd)
{
    uint32_t res;
    res = dataTrans->recvData(dataBuffer, 512);     // get data from Hans

    if(!res) {                                      // failed to get data? internal error!
        logHdd(LOG_ERROR, "TranslatedDisk::onStHttp - failed to receive data...");
        dataTrans->setStatus(EINTRN);
        return;
    }

    dataBuffer[511] = 0;                            // make sure the text from ST is terminated

//    TDownloadRequest tdr;
//    tdr.srcUrl          = std::string((const char*)dataBuffer);
//    tdr.dstDir          = "";
//    tdr.downloadType    = DWNTYPE_LOG_HTTP;
//    tdr.checksum        = 0;                        // special case - don't check checsum
//    tdr.pStatusByte     = NULL;      // update status byte
//    Downloader::add(tdr);
//    logHdd(LOG_DEBUG, "TranslatedDisk::onStHttp() %s", dataBuffer);

    logHdd(LOG_DEBUG, "ST HTTP: %s", dataBuffer);
    dataTrans->setStatus(E_OK);
}


const char *TranslatedDisk::functionCodeToName(int code)
{
    switch(code) {
        case TRAN_CMD_IDENTIFY:             return "TRAN_CMD_IDENTIFY";
        case TRAN_CMD_GETDATETIME:          return "TRAN_CMD_GETDATETIME";
        case TRAN_CMD_SENDSCREENCAST:       return "TRAN_CMD_SENDSCREENCAST";
        case TRAN_CMD_SCREENCASTPALETTE:    return "TRAN_CMD_SCREENCASTPALETTE";
        case TRAN_CMD_SCREENSHOT_CONFIG:    return "TRAN_CMD_SCREENSHOT_CONFIG";
        case ST_LOG_TEXT:                   return "ST_LOG_TEXT";
        case ST_LOG_HTTP:                   return "ST_LOG_HTTP";

        case GEMDOS_Dsetdrv:            return "GEMDOS_Dsetdrv";
        case GEMDOS_Dgetdrv:            return "GEMDOS_Dgetdrv";
        case GEMDOS_Dsetpath:           return "GEMDOS_Dsetpath";
        case GEMDOS_Dgetpath:           return "GEMDOS_Dgetpath";
        case GEMDOS_Fsetdta:            return "GEMDOS_Fsetdta";
        case GEMDOS_Fgetdta:            return "GEMDOS_Fgetdta";
        case GEMDOS_Fsfirst:            return "GEMDOS_Fsfirst";
        case GEMDOS_Fsnext:             return "GEMDOS_Fsnext";
        case GEMDOS_Dfree:              return "GEMDOS_Dfree";
        case GEMDOS_Dcreate:            return "GEMDOS_Dcreate";
        case GEMDOS_Ddelete:            return "GEMDOS_Ddelete";
        case GEMDOS_Frename:            return "GEMDOS_Frename";
        case GEMDOS_Fdatime:            return "GEMDOS_Fdatime";
        case GEMDOS_Fdelete:            return "GEMDOS_Fdelete";
        case GEMDOS_Fattrib:            return "GEMDOS_Fattrib";
        case GEMDOS_Fcreate:            return "GEMDOS_Fcreate";
        case GEMDOS_Fopen:              return "GEMDOS_Fopen";
        case GEMDOS_Fclose:             return "GEMDOS_Fclose";
        case GEMDOS_Fread:              return "GEMDOS_Fread";
        case GEMDOS_Fwrite:             return "GEMDOS_Fwrite";
        case GEMDOS_Fseek:              return "GEMDOS_Fseek";
        case GEMDOS_Tgetdate:           return "GEMDOS_Tgetdate";
        case GEMDOS_Tsetdate:           return "GEMDOS_Tsetdate";
        case GEMDOS_Tgettime:           return "GEMDOS_Tgettime";
        case GEMDOS_Tsettime:           return "GEMDOS_Tsettime";

        case GEMDOS_Pexec:              return "GEMDOS_Pexec & sub commands";

        case GD_CUSTOM_initialize:      return "GD_CUSTOM_initialize";
        case GD_CUSTOM_getConfig:       return "GD_CUSTOM_getConfig";
        case GD_CUSTOM_ftell:           return "GD_CUSTOM_ftell";
        case GD_CUSTOM_getRWdataCnt:    return "GD_CUSTOM_getRWdataCnt";
        case GD_CUSTOM_getFileGroup:    return "GD_CUSTOM_getFileGroup";
        case GD_CUSTOM_Fsnext_last:     return "GD_CUSTOM_Fsnext_last";
        case GD_CUSTOM_getBytesToEOF:   return "GD_CUSTOM_getBytesToEOF";
        case GD_CUSTOM_setBootDrive:    return "GD_CUSTOM_setBootDrive";
        case BIOS_Drvmap:               return "BIOS_Drvmap";
        case BIOS_Mediach:              return "BIOS_Mediach";
        case BIOS_Getbpb:               return "BIOS_Getbpb";

        case ACC_GET_MOUNTS:            return "ACC_GET_MOUNTS";
        case ACC_UNMOUNT_DRIVE:         return "ACC_UNMOUNT_DRIVE";
        case TEST_READ:                 return "TEST_READ";
        case TEST_WRITE:                return "TEST_WRITE";
        case TEST_GET_ACSI_IDS:         return "TEST_GET_ACSI_IDS";
        case TEST_SET_ACSI_ID:          return "TEST_SET_ACSI_ID";

        default:                        return "unknown";
    }
}

void TranslatedDisk::initAsciiTranslationTable(void)
{
    memset(asciiAtariToPc, 0, 256);

    asciiAtariToPc[128] = 'C';
    asciiAtariToPc[129] = 'u';
    asciiAtariToPc[130] = 'e';
    asciiAtariToPc[131] = 'a';
    asciiAtariToPc[132] = 'a';
    asciiAtariToPc[133] = 'a';
    asciiAtariToPc[134] = 'a';
    asciiAtariToPc[135] = 'c';
    asciiAtariToPc[136] = 'e';
    asciiAtariToPc[137] = 'e';
    asciiAtariToPc[138] = 'e';
    asciiAtariToPc[139] = 'i';
    asciiAtariToPc[140] = 'i';
    asciiAtariToPc[141] = 'i';
    asciiAtariToPc[142] = 'A';
    asciiAtariToPc[143] = 'A';
    asciiAtariToPc[144] = 'E';
    asciiAtariToPc[145] = 'a';
    asciiAtariToPc[146] = 'A';
    asciiAtariToPc[147] = 'o';
    asciiAtariToPc[148] = 'o';
    asciiAtariToPc[149] = 'o';
    asciiAtariToPc[150] = 'u';
    asciiAtariToPc[151] = 'u';
    asciiAtariToPc[152] = 'y';
    asciiAtariToPc[153] = 'o';
    asciiAtariToPc[154] = 'U';
    asciiAtariToPc[155] = 'c';
    asciiAtariToPc[156] = 'p';
    asciiAtariToPc[157] = 'Y';
    asciiAtariToPc[158] = 's';
    asciiAtariToPc[159] = 'f';
    asciiAtariToPc[160] = 'a';
    asciiAtariToPc[161] = 'i';
    asciiAtariToPc[162] = 'o';
    asciiAtariToPc[163] = 'u';
    asciiAtariToPc[164] = 'n';
    asciiAtariToPc[165] = 'N';
    asciiAtariToPc[166] = 'a';
    asciiAtariToPc[167] = 'o';
    asciiAtariToPc[173] = 'i';
    asciiAtariToPc[176] = 'a';
    asciiAtariToPc[177] = 'o';
    asciiAtariToPc[178] = 'O';
    asciiAtariToPc[179] = 'o';
    asciiAtariToPc[180] = 'e';
    asciiAtariToPc[181] = 'E';
    asciiAtariToPc[182] = 'A';
    asciiAtariToPc[183] = 'A';
    asciiAtariToPc[184] = 'O';
}

bool TranslatedDisk::pathContainsWildCards(const char *path)
{
    for(int i=0; i<2048; i++) {         // go through the string. Limit length to 2048
        char in = path[i];

        if(in == 0) {                   // if it's string terminator, quit
            return false;
        }

        if(in == '?' || in == '*') {    // it's a wild card? return true
            return true;
        }
    }

    return false;                       // no wild card found
}

void TranslatedDisk::convertAtariASCIItoPc(char *path)
{
    int i, len;

    // like TOS: also '+ , ; = [ ]' (every host can store them) and the Atari chars 0x80 - 0xff - those are kept here and
    // become UTF-8 (or U+F7xx) host chars in libdospath (atariNameToHost), so the Atari gets the same name back.
    // '< > | "' and control chars still become '_' - Windows / FAT can't store them.
    const char *allowed = "!#$%&'()~^@-_{};=";
    #define ALLOWED_COUNT   17

    len = strlen(path);

    if(len >= 2048) {                                                   // probably no terminating char? go only this far
        len = 2048;
    }

    for(i=0; i<len; i++) {                                              // go through the string
        char in = path[i];

        if(in == 0) {                                                   // if it's string terminator, quit
            return;
        }

        //------------------------
        // check if it's one of the directly usable chars
        if(in >= 33 && in <= 58) {                                      // printable chars, numbers? OK
            continue;
        }

        if(in >= 64 && in <= 122) {                                     // letters, other printable chars? ok
            continue;
        }

        if(in == '?' || in == '*') {                                    // wild cards? ok
            continue;
        }

        if(in == ' ') {                                                 // like TOS: a space ends the name - 'SP CE.TXT' is 'SP'
            int end = i;                                                // (TOS 4: only the name part - 'SP.TXT')
            while(end < len && path[end] != '\\' && path[end] != '/' && !(isTos4() && path[end] == '.')) {  // drop the rest of this name
                end++;
            }
            memmove(path + i, path + end, len - end + 1);               // + 1: with the terminator
            len -= end - i;
            i--;                                                        // check the char that moved here (separator / end)
            continue;
        }

        //------------------------
        bool isAllowed = false;
        for(int j=0; j<ALLOWED_COUNT; j++) {    // try to find this char in allowed characters array
            if(in == allowed[j]) {
                isAllowed = true;
                break;
            }
        }

        if(isAllowed) {                         // it's allowed char, let it be
            continue;
        }

        //------------------------
        // if it's not from the supported chars, try to convert it
        unsigned int uin    = (unsigned char) in;

        if(uin >= 0x80) {                       // Atari char - keep it (see above)
            continue;
        }
        char conv           = asciiAtariToPc[uin];

        if(conv == 0) {                                                 // we don't have a good replacement? replace with '_'
            path[i] = '_';
        } else {                                                        // we got a replacement, use it!
            path[i] = conv;
        }
    }
}

// CE_DD.PRG VBL asks for this every 3 seconds
void TranslatedDisk::getScreenShotConfig(uint8_t *cmd)
{
    Settings s(mac);
    bool live       = ScreencastAcsiCommand::liveActive();
    int  frameSkip  = ScreencastAcsiCommand::frameSkipForFps(s.getInt("SCREENCAST_FPS", SCREENCAST_FPS_DEFAULT));

    dataTrans->addDataByte(events.screenShotVblEnabled);                // 0: screenshots VBL enabled - not used by newer CE_DD

    // requests from the web UI for this device - taken, so each is handed over only once
    uint8_t reqs = deviceRequestTake(ConnectedDevices::macToString(mac), DEVREQ_SCREENSHOT | DEVREQ_RESET_ANY);
    dataTrans->addDataByte((reqs & DEVREQ_SCREENSHOT) != 0);            // 1: take one screenshot?

    dataTrans->addDataByte(live);                                       // 2: send screencast frames?
    dataTrans->addDataByte(frameSkip);                                  // 3: VBLs between screencast frames

    // 4: IKBD emulation through the cartridge (ce_pico_cart) - CE_DD passes the host's keyboard / mouse / joystick from
    // ROM4 to TOS when this is 1. Set in the web UI (ikbd.html, cartridge devices only), off by default.
    bool ikbdEmulation = s.getBool("IKBD_EMULATION", false);
    dataTrans->addDataByte(ikbdEmulation);

    // 5: reset the ST - 0: no, 1: warm, 2: cold. Older CE_DD doesn't read it.
    uint8_t reset = (reqs & DEVREQ_RESET_COLD) ? 2 : ((reqs & DEVREQ_RESET_WARM) ? 1 : 0);
    dataTrans->addDataByte(reset);

    if(reset) {
        logHdd(LOG_INFO, "getScreenShotConfig - sending %s reset request to CE_DD", (reset == 2) ? "cold" : "warm");
    }

    logHdd(LOG_DEBUG, "getScreenShotConfig - live: %d, frameSkip: %d, ikbdEmulation: %d", (int) live, frameSkip, (int) ikbdEmulation);

    dataTrans->padDataToMul16();
    dataTrans->setStatus(E_OK);
}

bool TranslatedDisk::driveIsEnabled(int driveIndex)
{
    if(driveIndex < 0 || driveIndex >= MAX_DRIVES) {        // out of bounds? fail
        return false;
    }

    return conf[driveIndex].enabled;
}

void TranslatedDisk::driveGetReport(int driveIndex, std::string &reportString)
{
    reportString = "";

    if(driveIndex < 0 || driveIndex >= MAX_DRIVES) {        // out of bounds? fail
        return;
    }

    if(!conf[driveIndex].enabled) {                         // not enabled? fail
        return;
    }

    reportString = "drive";     // TODO: get drive type (config / usb / shared) from mounter
}
