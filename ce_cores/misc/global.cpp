#include <stdio.h>
#include <string>
#include <deque>
#include <map>
#include <ctype.h>
#include <pthread.h>
#include "utils.h"
#include "global.h"
#include "debug.h"

// These were global const string constants, but now they depend on .env content, so they are now
// loaded on app start and used when needed.
std::string corePath;
std::string FDD_TEST_IMAGE_PATH_AND_FILENAME;
std::string PATH_CE_DD_BS_L1;
std::string PATH_CE_DD_BS_L2;
std::string PATH_CE_DD_PRG_PATH_AND_FILENAME;
std::string CONFIG_DRIVE_PATH;      // the config drive - served read only, straight from where it's installed / built
std::string CONFIG_DRIVE_INF_DIR;   // generated DESKTOP.INF / NEWDESK.INF, shown in root of the config drive

typedef struct {
    int         action;     // FDD_ACTION_*
    std::string mac;        // mac of the device as 12 hex chars
} FddActionItem;

static std::deque<FddActionItem> fddActions;
static pthread_mutex_t fddActionsMutex = PTHREAD_MUTEX_INITIALIZER;

#define FDD_ACTIONS_MAX     32      // don't let the queue grow forever if FDD thread doesn't take the actions

void fddActionPush(int action, const std::string& mac)
{
    FddActionItem item;
    item.action = action;
    item.mac = mac;

    pthread_mutex_lock(&fddActionsMutex);

    if(fddActions.size() >= FDD_ACTIONS_MAX) {      // queue full? drop the oldest action
        fddActions.pop_front();
        logFdd(LOG_WARNING, "fddActionPush - too many waiting floppy actions, dropping the oldest one");
    }

    fddActions.push_back(item);
    pthread_mutex_unlock(&fddActionsMutex);
}

bool fddActionPop(int& action, std::string& mac)
{
    bool got = false;

    pthread_mutex_lock(&fddActionsMutex);

    if(!fddActions.empty()) {
        action = fddActions.front().action;
        mac = fddActions.front().mac;
        fddActions.pop_front();
        got = true;
    }

    pthread_mutex_unlock(&fddActionsMutex);
    return got;
}

static std::map<std::string, uint8_t> deviceRequests;      // mac (12 upper case hex chars) -> DEVREQ_* bits
static pthread_mutex_t deviceRequestsMutex = PTHREAD_MUTEX_INITIALIZER;

static std::string normalizeMac(const std::string& mac)    // "2c:cf:67:c4:b1:e5" -> "2CCF67C4B1E5"
{
    std::string out;
    for(char c : mac) {
        if(c != ':' && c != '-') {
            out += (char) toupper((unsigned char) c);
        }
    }
    return out;
}

void deviceRequestSet(const std::string& mac, uint8_t req)
{
    std::string key = normalizeMac(mac);
    if(key.empty()) {
        logHdd(LOG_WARNING, "deviceRequestSet - no mac, request 0x%02x ignored", req);
        return;
    }

    pthread_mutex_lock(&deviceRequestsMutex);
    uint8_t& cur = deviceRequests[key];
    if(req & DEVREQ_RESET_ANY) {            // the last reset request wins
        cur &= ~DEVREQ_RESET_ANY;
    }
    cur |= req;
    pthread_mutex_unlock(&deviceRequestsMutex);
}

uint8_t deviceRequestPeek(const std::string& mac)
{
    return deviceRequestTake(mac, 0);
}

uint8_t deviceRequestTake(const std::string& mac, uint8_t mask)
{
    std::string key = normalizeMac(mac);
    uint8_t got = 0;

    pthread_mutex_lock(&deviceRequestsMutex);
    auto it = deviceRequests.find(key);
    if(it != deviceRequests.end()) {
        got = it->second;
        it->second &= ~mask;
        if(it->second == 0) {
            deviceRequests.erase(it);
        }
    }
    pthread_mutex_unlock(&deviceRequestsMutex);

    return mask ? (got & mask) : got;
}

static std::deque<FwUpdateRequest> fwUpdateRequests;
static pthread_mutex_t fwUpdateRequestsMutex = PTHREAD_MUTEX_INITIALIZER;

#define FW_UPDATE_REQUESTS_MAX  8

void fwUpdateRequestPush(const FwUpdateRequest& req)
{
    pthread_mutex_lock(&fwUpdateRequestsMutex);

    if(fwUpdateRequests.size() >= FW_UPDATE_REQUESTS_MAX) {    // core doesn't take them? drop the oldest
        fwUpdateRequests.pop_front();
    }

    fwUpdateRequests.push_back(req);
    pthread_mutex_unlock(&fwUpdateRequestsMutex);
}

bool fwUpdateRequestPop(const std::string& dev, FwUpdateRequest& req)
{
    bool got = false;

    pthread_mutex_lock(&fwUpdateRequestsMutex);

    for(auto it = fwUpdateRequests.begin(); it != fwUpdateRequests.end(); ++it) {
        if(it->dev == dev) {
            req = *it;
            fwUpdateRequests.erase(it);
            got = true;
            break;
        }
    }

    pthread_mutex_unlock(&fwUpdateRequestsMutex);
    return got;
}

void preloadGlobalsFromDotEnv(void)
{
    corePath = Utils::dotEnvValue("BIN_DIR");     // path to where the core service is stored

    FDD_TEST_IMAGE_PATH_AND_FILENAME = Utils::mergeHostPaths3(corePath, FDD_TEST_IMAGE_JUST_FILENAME);

    // The config drive is used directly from here (no runtime copy anymore) - the Atari can't write to it, see
    // TranslatedDisk::isReadOnlyDrive(). The old key CONFIG_DRIVE_PATH pointed to a copy made on start and is ignored,
    // so an old customized .env can't point to a stale copy.
    CONFIG_DRIVE_PATH = Utils::dotEnvValue("CONFIG_DRIVE_DIR", Utils::mergeHostPaths3(corePath, "configdrive").c_str());

    // generated .INF files can't go to the read only config drive
    CONFIG_DRIVE_INF_DIR = Utils::mergeHostPaths3(Utils::dotEnvValue("DATA_DIR"), "configdrive_inf");

    // path to where the drivers inside the config drive are stored
    std::string driversPath = Utils::mergeHostPaths3(CONFIG_DRIVE_PATH, "drivers");

    // files loaded on start - take them from .env, fall back to drivers path if not specified there
    PATH_CE_DD_BS_L1 = Utils::dotEnvValue("CE_DD_BS_L1_FILE", Utils::mergeHostPaths3(driversPath, "ce_dd.bs").c_str());
    PATH_CE_DD_BS_L2 = Utils::dotEnvValue("CE_DD_BS_L2_FILE", Utils::mergeHostPaths3(driversPath, "ce_dd_l2.bs").c_str());
    PATH_CE_DD_PRG_PATH_AND_FILENAME = Utils::dotEnvValue("CE_DD_PRG_FILE", Utils::mergeHostPaths3(driversPath, "ce_dd.prg").c_str());


    logHdd(LOG_DEBUG, "CORE_PATH        : %s", corePath.c_str());
    logHdd(LOG_DEBUG, "driversPath      : %s", driversPath.c_str());
    logHdd(LOG_DEBUG, "CONFIG_DRIVE_DIR : %s", CONFIG_DRIVE_PATH.c_str());
    logHdd(LOG_DEBUG, "config drive INF : %s", CONFIG_DRIVE_INF_DIR.c_str());
    logHdd(LOG_DEBUG, "CE_DD_BS_L1_FILE : %s", PATH_CE_DD_BS_L1.c_str());
    logHdd(LOG_DEBUG, "CE_DD_BS_L2_FILE : %s", PATH_CE_DD_BS_L2.c_str());
    logHdd(LOG_DEBUG, "CE_DD_PRG_FILE   : %s", PATH_CE_DD_PRG_PATH_AND_FILENAME.c_str());
}

// check that all the files loaded on start and all the dirs from .env exist, return false if something is missing
bool checkStartupFilesAndDirs(void)
{
    bool allGood = true;

    // files loaded by ce_cores at start
    std::string logoPath = Utils::dotEnvValue("CE_LOGO_FILE", "ce_logo.bin");
    const char* files[][2] = {
        {"CE_DD_BS_L1_FILE", PATH_CE_DD_BS_L1.c_str()},
        {"CE_DD_BS_L2_FILE", PATH_CE_DD_BS_L2.c_str()},
        {"CE_DD_PRG_FILE",   PATH_CE_DD_PRG_PATH_AND_FILENAME.c_str()},
        {"CE_LOGO_FILE",     logoPath.c_str()}
    };

    for(size_t i=0; i<sizeof(files)/sizeof(files[0]); i++) {
        FILE *f = fopen(files[i][1], "rb");     // try to open the file for reading

        if(!f) {
            logHdd(LOG_ERROR, "Startup check - %s - cannot open file '%s'", files[i][0], files[i][1]);
            printf("Startup check - %s - cannot open file '%s'\n", files[i][0], files[i][1]);
            allGood = false;
            continue;
        }

        fclose(f);
    }

    // dirs specified in .env
    const char* dirKeys[] = {"CE_DIR", "BIN_DIR", "DATA_DIR", "LOG_DIR", "PID_DIR", "SETTINGS_DIR"};

    for(size_t i=0; i<sizeof(dirKeys)/sizeof(dirKeys[0]); i++) {
        std::string dir = Utils::dotEnvValue(dirKeys[i]);

        if(dir.empty() || !Utils::dirExists(dir)) {
            logHdd(LOG_ERROR, "Startup check - %s - directory '%s' does not exist", dirKeys[i], dir.c_str());
            printf("Startup check - %s - directory '%s' does not exist\n", dirKeys[i], dir.c_str());
            allGood = false;
        }
    }

    if(CONFIG_DRIVE_PATH.empty() || !Utils::dirExists(CONFIG_DRIVE_PATH)) {     // not a .env key on its own - has a default
        logHdd(LOG_ERROR, "Startup check - CONFIG_DRIVE_DIR - directory '%s' does not exist", CONFIG_DRIVE_PATH.c_str());
        printf("Startup check - CONFIG_DRIVE_DIR - directory '%s' does not exist\n", CONFIG_DRIVE_PATH.c_str());
        allGood = false;
    }

    return allGood;
}
