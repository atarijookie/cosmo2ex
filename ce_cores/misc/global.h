#ifndef GLOBAL_H
#define GLOBAL_H

#include <string>
#include <stdint.h>
#include <pthread.h>

#define DEV_FEATURE_CART    16      // CE on the Atari cartridge port (ce_pico_cart) - no IDs, one device
#define DEV_FEATURE_IKBD    8
#define DEV_FEATURE_FDD     4
#define DEV_FEATURE_SCSI    2
#define DEV_FEATURE_ACSI    1

#define FD_EMPTY    -1

#define CMD_MARK_READ               0xF000                              // this is not sent from host, but just a mark that this uint16_t has been read and you shouldn't continue to read further

#define MFM_4US     1
#define MFM_6US     2
#define MFM_8US     3

#define VERSION_STRING          "Cosmo2ex v4.00 (by Jookie)"
#define VERSION_STRING_SHORT    "4.00"
#define DATE_STRING             "01/11/26"
                              // MM/DD/YY


#define DEVTYPE_OFF                 0
#define DEVTYPE_SD_UNUSED           1       // SD card on old HW only - this HW has no SD card slot, treated as DEVTYPE_OFF; number kept so stored settings keep their meaning
#define DEVTYPE_RAW                 2
#define DEVTYPE_TRANSLATED          3
#define DEVTYPE_SLM                 4       // Atari SLM605 / SLM804 laser printer (ACSI only), see hdd/slm/

// types of devices / modules we support
#define HOSTMOD_CONFIG              1
#define HOSTMOD_LINUX_TERMINAL      2
#define HOSTMOD_TRANSLATED_DISK     3
#define HOSTMOD_NETWORK_ADAPTER     4
#define HOSTMOD_FDD_SETUP           5
#define HOSTMOD_MEDIA_STREAMING     6       // video / audio player - CE_VIDEO.TTP, CE_AUDIO.TTP, see hdd/media/
// 7 = HOSTMOD_RAW_NET - answered on the Pico itself (ce_pico_hdd/sting_net.h, for ce_eth.stx), never comes here
#define HOSTMOD_BROWSER             8       // web browser - CE_BROWS.PRG, see hdd/browser/

//////////////////////////////////////////////////////
// commands for HOSTMOD_TRANSLATED_DISK
#define TRAN_CMD_IDENTIFY           0
#define TRAN_CMD_GETDATETIME        1
#define TRAN_CMD_SENDSCREENCAST     2
#define TRAN_CMD_SCREENCASTPALETTE  3
#define TRAN_CMD_SCREENSHOT_CONFIG  4
// ...other commands are just function codes from gemdos.h


//////////////////////////////////////////////////////
// HDD interface types
#define HDD_IF_ACSI     1
#define HDD_IF_SCSI     2
#define HDD_IF_CART     3       // cartridge port (ce_pico_cart): any ACSI ID in the commands means the CE_DD / TRANSLATED ID

#define SCSI_MACHINE_UNKNOWN    0
#define SCSI_MACHINE_TT         1
#define SCSI_MACHINE_FALCON     2

//////////////////////////////////////////////////////
// chip interface types
#define CHIPIF_UNKNOWN  -1
#define CHIPIF_DUMMY    0
#define CHIPIF_V1_V2    1       // Hans + CPLD, Franz, via SPI
#define CHIPIF_V3       3       // Hosts via SPI
#define CHIPIF_V4       4       // Franz via SPI, ACSI via GPIO
#define CHIPIF_RASCSI   8
#define CHIPIF_NETWORK  9

//////////////////////////////////////////////////////

typedef struct {
    int  version;               // returned from Hans: HW version (1 for HW from 2014, 2 for HW from 2015, 3 for HW from 2020)
    int  hddIface;              // returned from Hans: HDD interface type (ACSI or SCSI (added in 2015))
    int  scsiMachine;           // when HwHddIface is HDD_IF_SCSI, this specifies what machine (TT or Falcon) is using this device
    uint16_t tosVersion;

    bool changed;               // true if the value has changes recently
} THwConfig;

extern int logLevel;

// commands sent from host to device
// #define CMD_WRITE_PROTECT_OFF    0x10
// #define CMD_WRITE_PROTECT_ON     0x20
// #define CMD_DISK_CHANGE_OFF      0x30
// #define CMD_DISK_CHANGE_ON       0x40
#define CMD_GET_FW_VERSION          0x60
// #define CMD_SET_DRIVE_ID_0       0x70
// #define CMD_SET_DRIVE_ID_1       0x80
#define CMD_CURRENT_TRACK           0x90        // followed by track #
// #define CMD_DRIVE_ENABLED        0xa0
// #define CMD_DRIVE_DISABLED       0xb0



#define FDD_ACTION_NONE     0
#define FDD_ACTION_INSERT   1
#define FDD_ACTION_EJECT    2
#define FDD_ACTION_SETTINGS 3       // device settings changed in the web UI - send them to the device

typedef struct {
    volatile bool screenShotVblEnabled;

    volatile bool hddReloadRaw;
    volatile bool hddReloadTranslated;

    volatile bool ikbdReloadConfig;

    volatile bool hddLedColors;         // LED colors changed in the web UI - send them to the devices
    volatile bool fddLedColors;
} InterProcessEvents;

extern InterProcessEvents events;

// floppy actions (insert / eject) from command socket thread to FDD thread - queued under mutex, so no action is lost
// and the mac always belongs to its action
void fddActionPush(int action, const std::string& mac);     // called by command socket thread
bool fddActionPop(int& action, std::string& mac);           // called by FDD thread, false if no action is waiting

// requests from the web UI for one device (by mac), handed to its CE_DD by the 3 s VBL poll (TRAN_CMD_SCREENSHOT_CONFIG)
#define DEVREQ_SCREENSHOT   0x01        // take one screenshot
#define DEVREQ_RESET_WARM   0x02        // warm reset of the ST
#define DEVREQ_RESET_COLD   0x04        // cold reset of the ST
#define DEVREQ_RESET_ANY    (DEVREQ_RESET_WARM | DEVREQ_RESET_COLD)

void    deviceRequestSet(const std::string& mac, uint8_t req);          // command socket thread; a reset replaces the other reset type
uint8_t deviceRequestPeek(const std::string& mac);                      // the waiting requests, not cleared
uint8_t deviceRequestTake(const std::string& mac, uint8_t mask);        // the waiting requests in mask, cleared

// firmware update requests from the web UI (command socket thread) to the HDD / FDD thread - see FwUpdateSender
typedef struct {
    std::string dev;        // "hdd" or "fdd" - which core handles it
    std::string mac;        // 12 hex chars
    std::string md5;        // MD5 of the .bin, 32 hex chars
    bool        abort;      // abort the running update instead
} FwUpdateRequest;

void fwUpdateRequestPush(const FwUpdateRequest& req);
bool fwUpdateRequestPop(const std::string& dev, FwUpdateRequest& req);   // the oldest request for this core

class ImageStorage;

typedef struct {
    int linuxTermFd;
    int configFd;
    int downloaderFd;
} ExternalServices;

extern ExternalServices externalServices;

//////////////////////////////////////////////////////

void preloadGlobalsFromDotEnv(void);
bool checkStartupFilesAndDirs(void);   // false if some file loaded on start or dir from .env is missing

#define SPECIAL_FDD_IMAGE_CE_CONF       100
#define SPECIAL_FDD_IMAGE_FDD_TEST      101


#define FDD_TEST_IMAGE_JUST_FILENAME            "fdd_test.st"

// These were global const string constants, but now they depend on .env content, so they are now
// loaded on app start and used when needed.
extern std::string corePath;
extern std::string FDD_TEST_IMAGE_PATH_AND_FILENAME;
extern std::string PATH_CE_DD_BS_L1;
extern std::string PATH_CE_DD_BS_L2;
extern std::string PATH_CE_DD_PRG_PATH_AND_FILENAME;
extern std::string CONFIG_DRIVE_PATH;
extern std::string CONFIG_DRIVE_INF_DIR;


#endif // GLOBAL_H
