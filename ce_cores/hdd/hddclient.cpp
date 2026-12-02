#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <errno.h>
#include <net/if.h>

#include "misc/global.h"
#include "misc/debug.h"
#include "hdd/hddclient.h"
#include "translated/translateddisk.h"
#include "native/scsi.h"
#include "native/scsi_defs.h"
#include "slm/slmprinter.h"
#include "../misc/utils.h"
#include "../misc/statusreport.h"
#include "network/netadapter.h"
#include "browser/browsermodule.h"
#include "media/mediamodule.h"
#include "media/hosttools.h"
#include "../chipinterface/fwupdatesender.h"

extern DebugVars    dbgVars;

HddClient::HddClient(ChipInterface* chipInterfaceIn, ClientInfo* ci)
{
    chipInterface = chipInterfaceIn;
    this->ci = ci;

    resetHwConfig();

    retryMod = new RetryModule();

    dataTrans = new AcsiDataTrans();
    dataTrans->setCommunicationObject(chipInterfaceIn, &ci->fdClient);
    dataTrans->setRetryObject(retryMod);

    scsi = new Scsi();
    scsi->setAcsiDataTrans(dataTrans);
    scsi->updateTranslatedBootMedia();   // update CE_DD bootsector with proper SCSI ID

    translated = new TranslatedDisk(dataTrans, &hwConfig);

    netAdapter = new NetAdapter(dataTrans);

    browser = new BrowserModule(dataTrans);

    media = new MediaModule(dataTrans, translated);

    slm = new SlmPrinter(dataTrans);
    slm->setWaitForCommand([this](uint32_t timeoutMs, uint8_t* cmd) { return slmWaitForCommand(timeoutMs, cmd); });
}

void HddClient::resetHwConfig(void)
{
    memset(&hwConfig, 0, sizeof(hwConfig));
    hwConfig.version        = 0;                    // unknown until Hans reports it
    hwConfig.hddIface       = HDD_IF_ACSI;          // assume ACSI until Hans reports the interface
    hwConfig.scsiMachine    = SCSI_MACHINE_UNKNOWN;
    hwConfig.tosVersion     = 0;
    hwConfig.changed        = false;
}

// call this when a new TCP client was accepted into this slot - don't let it inherit state of the previous client
void HddClient::onClientConnected(void)
{
    logHdd(LOG_DEBUG, "HddClient::onClientConnected - resetting client state");

    resetHwConfig();                        // new device - HW info will come with its FW version
    scsi->setHddIface(hwConfig.hddIface);   // keep CE_DD bootsector in sync with hwConfig

    retryMod->clear();                      // previous client's command / data must not be used for RETRY
    dataTrans->clear();

    translated->resetClientState();         // close files, drop find storages, reset current drive & paths

    slm->reset();                           // new device - printer as after power on

    browser->reset();                       // new device - its ce_browser starts when CE_BROWS.PRG asks
    HostTools::refresh();                   // which programs the config drive shows - known before the desktop lists it

    media->reset();                         // new device - no stream, ce_media starts when CE_VIDEO / CE_AUDIO asks
}

HddClient::~HddClient()
{
    delete dataTrans;
    delete retryMod;

    delete scsi;
    scsi = NULL;

    delete translated;
    delete netAdapter;
    delete browser;
    delete media;
    delete slm;
}

bool HddClient::handleHdd(uint8_t* inBuff)
{
    bool isAcsiCommand = false;

    switch(inBuff[3]) {
        case ATN_FW_VERSION:
            handleFwVersion_hans();
            break;

        case ATN_FW_INFO:
            chipInterface->storeFwInfo(ci);
            break;

        case ATN_FW_UPDATE_STATUS:
            if(fwSender) {
                fwSender->onStatus(ci);
            }
            break;

        case ATN_ACSI_COMMAND:
            isAcsiCommand = true;
            dbgVars.isInHandleAcsiCommand = 1;
            handleAcsiCommand(inBuff + 8);
            dbgVars.isInHandleAcsiCommand = 0;
        break;

    default:
        logHdd(LOG_ERROR, "HddClient received weird ATN code %02x waitForAtn()", inBuff[3]);
        break;
    }

    return isAcsiCommand;
}

void HddClient::handleAcsiCommand(uint8_t *bufIn)
{
    logHdd(LOG_DEBUG, "\n");

    dbgVars.prevAcsiCmdTime = dbgVars.thisAcsiCmdTime;
    dbgVars.thisAcsiCmdTime = Utils::getCurrentMs();

    uint8_t justCmd, tag1, tag2, module;
    uint8_t *pCmd;
    uint8_t isIcd = false;
    uint8_t wasHandled = false;

    AcsiIDinfo* acsiIdInfo = scsi->getAcsiIDinfo();

    if(hwConfig.hddIface == HDD_IF_CART) {                  // cartridge: there's just one device, any ID means the CE one
        uint8_t ceId = (acsiIdInfo->ceddId != ACSI_ID_NONE) ? acsiIdInfo->ceddId : CEDD_DEFAULT_ACSI_ID;
        bufIn[0] = (bufIn[0] & 0x1f) | (ceId << 5);
    }

    uint8_t acsiId = bufIn[0] >> 5;                            // get just ACSI ID
    if(acsiIdInfo->acsiIDdevType[acsiId] == DEVTYPE_OFF && hwConfig.hddIface != HDD_IF_CART) {    // if this ACSI ID is off, reply with error and quit
        logHdd(LOG_WARNING, "HddClient::handleAcsiCommand - acsiId %d is OFF, sending CHECK CONDITION", acsiId);
        dataTrans->clear();                                     // drop data / direction left over from previous command, send just status
        dataTrans->setStatus(SCSI_ST_CHECK_CONDITION);
        dataTrans->sendDataAndStatus();
        return;
    }

    if((acsiIdInfo->slmIDbits & (1 << acsiId)) && hwConfig.hddIface != HDD_IF_CART) {  // SLM laser printer? It has its own command set, no retries
        handleSlmCommand(bufIn);
        return;
    }

    isIcd   = ((bufIn[0] & 0x1f) == 0x1f);              // it's an ICD command, if lowest 5 bits are all set in the cmd[0]
    pCmd    = (!isIcd) ? bufIn : (bufIn + 1);           // get the pointer to where the command starts

    justCmd = pCmd[0] & 0x1f;                           // get only command

    tag1    = pCmd[1];                                  // CE tag ('C', 'E') can be found on position 2 and 3
    tag2    = pCmd[2];

    module  = pCmd[3];                                  // get the host module ID

    if(isIcd){
        logHdd(LOG_DEBUG, "handleAcsiCommand: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x isIcd",
                   bufIn[0], bufIn[1], bufIn[2], bufIn[3], bufIn[4], bufIn[5], bufIn[6], bufIn[7], bufIn[8], bufIn[9], bufIn[10], bufIn[11], bufIn[12], bufIn[13]);
    } else {
        logHdd(LOG_DEBUG, "handleAcsiCommand: %02x %02x %02x %02x %02x %02x", bufIn[0], bufIn[1], bufIn[2], bufIn[3], bufIn[4], bufIn[5]);
    }

    // if it's the retry module (highest bit in HOSTMOD is set), let it go before the big switch for modules,
    // because it will change the command and let it possibly run trough the correct module
    if(justCmd == 0 && tag1 == 'C' && tag2 == 'E' && (module & 0x80) != 0) {                         // if it's a RETRY attempt...
        module = module & 0x7f;                 // remove RETRY bit from module

        if(!isIcd) {                            // short command?
            bufIn[3] = bufIn[3] & 0x7f;         // remove RETRY bit from HOSTMOD_ code
        } else {                                // long command?
            bufIn[4] = bufIn[4] & 0x7f;         // remove RETRY bit from HOSTMOD_ code
        }

        bool gotThisCmd = retryMod->gotThisCmd(bufIn, isIcd);       // first check if we got this command buffered, or not

        if(gotThisCmd) {                                    // if got this command buffered
            retryMod->restoreCmdFromCopy(bufIn, isIcd, justCmd, tag1, tag2, module);
            pCmd = (!isIcd) ? bufIn : (bufIn + 1);          // get the pointer to where the command starts

            logHdd(LOG_DEBUG, "handleAcsiCommand -- doing retry for cmd: %02x %02x %02x %02x %02x %02x", bufIn[0], bufIn[1], bufIn[2], bufIn[3], bufIn[4], bufIn[5]);

            int dataDir = retryMod->getDataDirection();
            if(dataDir == DATA_DIRECTION_READ) {            // if it's READ operation, retry using stored data and don't let the right module to handle it
                dataTrans->sendDataAndStatus(true);         // send data and status using data stored in RETRY module
                wasHandled = true;
                return;
            }

            // if it got here, it's a WRITE operation, let the right module to handle it
        } else {                                            // if this command was not buffered, we have received it for the first time and we need to process it like usually
            // as we didn't process it yet, make copy of it
            retryMod->makeCmdCopy(bufIn, isIcd, justCmd, tag1, tag2, module);
        }
    } else {            // if it's not retry module, make copy of everything
        retryMod->makeCmdCopy(bufIn, isIcd, justCmd, tag1, tag2, module);
    }

    // ok, so the ID is right, let's see what we can do
    if(justCmd == 0 && tag1 == 'C' && tag2 == 'E') {    // if the command is 0 (TEST UNIT READY) and there's this CE tag
        logHdd(LOG_DEBUG, "handleAcsiCommand - CE specific command - module: %02x", module);

        switch(module) {

        case HOSTMOD_TRANSLATED_DISK:                   // translated disk command?
            wasHandled = true;
            translated->processCommand(pCmd);
            break;

        case HOSTMOD_NETWORK_ADAPTER:                   // fake STinG (ce_fakesting)
            wasHandled = true;
            netAdapter->processCommand(pCmd);
            break;

        case HOSTMOD_BROWSER:                           // web browser (CE_BROWS.PRG)
            wasHandled = true;
            browser->processCommand(pCmd);
            break;

        case HOSTMOD_MEDIA_STREAMING:                   // video / audio player (CE_VIDEO.TTP, CE_AUDIO.TTP)
            wasHandled = true;
            media->processCommand(pCmd);
            break;
        }
    }

    if(!wasHandled) {           // if the command was not previously handled, it's probably just some SCSI command
        scsi->processCommand(bufIn);                    // process the command
    }
}

void HddClient::handleSlmCommand(uint8_t *bufIn)
{
    AcsiIDinfo* acsiIdInfo = scsi->getAcsiIDinfo();
    uint8_t cmd[ACSI_CMD_SIZE];
    memcpy(cmd, bufIn, ACSI_CMD_SIZE);

    while(true) {
        if(hwConfig.hddIface == HDD_IF_SCSI) {          // printer is ACSI only, on SCSI this ID isn't even enabled - see getIdBits()
            logHdd(LOG_WARNING, "HddClient::handleSlmCommand - SLM printer on SCSI bus is not supported");
            dataTrans->clear();
            dataTrans->setStatus(SCSI_ST_CHECK_CONDITION);
            dataTrans->sendDataAndStatus();
            return;
        }

        bool gotOtherCmd = slm->processCommand(cmd, cmd);   // printing multiple pages can end by another command, which is then in cmd

        if(!gotOtherCmd) {
            return;
        }

        if((acsiIdInfo->slmIDbits & (1 << (cmd[0] >> 5))) == 0) {     // not for printer? handle it the usual way
            handleAcsiCommand(cmd);
            return;
        }
    }
}

// While printing multiple pages, wait for the next ACSI command (STOP PRINT). Other packets from the device (e.g. the
// FW version it sends every second) are handled / dropped meanwhile.
bool HddClient::slmWaitForCommand(uint32_t timeoutMs, uint8_t* cmd)
{
    static uint8_t inBuf[INBUF_SIZE];       // only the core HDD thread gets here, and it's too big for stack
    Timeout timeout(timeoutMs);

    while(!timeout.expired()) {
        if(!chipInterface->actionNeeded(ci, inBuf)) {
            Utils::sleepMs(1);
            continue;
        }

        uint8_t atnCode = inBuf[3];

        if(atnCode == ATN_ACSI_COMMAND) {
            memcpy(cmd, inBuf + 8, ACSI_CMD_SIZE);
            chipInterface->dropRestOfData(ci, inBuf, INBUF_SIZE);
            return true;
        }

        if(atnCode == ATN_FW_VERSION) {
            handleFwVersion_hans();
        }

        if(atnCode == ATN_FW_UPDATE_STATUS && fwSender) {   // update running while printing
            fwSender->onStatus(ci);
        }

        chipInterface->dropRestOfData(ci, inBuf, INBUF_SIZE);
    }

    return false;
}

void HddClient::onMacUpdated(void)
{
    StatusReport::storeTosAndMachine(ci->mac, hwConfig.tosVersion, hwConfig.scsiMachine);

    scsi->setMac(ci->mac);
    translated->setMac(ci->mac);
}

void HddClient::handleFwVersion_hans(void)
{
    uint8_t xilinxInfo = chipInterface->getFWversionHdd(ci);
    extractInterfaceInfo(xilinxInfo);

    onMacUpdated();

    // send enabled hdd ids to device
    uint8_t config[2];
    config[0] = CMD_ACSI_CONFIG;
    config[1] = getIdBits();        // get the enabled IDs
    chipInterface->sendHeaderAndDataToChip(ci->fdClient, CMD_ACSI_CONFIG, config, 2);

    chipInterface->sendLedColorsIfNotSent(ci, true);    // after the other settings, once per connection

    //----------------------------------
    // if HW info changed
    if(hwConfig.changed) {
        hwConfig.changed = false;

        scsi->setHddIface(hwConfig.hddIface);       // ACSI or SCSI - CE_DD bootsector stores the ID differently for each
        scsi->updateTranslatedBootMedia();   // also update CE_DD bootsector with proper SCSI ID

        saveHwConfig();                             // save the new config
    }
}

uint8_t HddClient::getIdBits(void)
{
    // get the bits from struct
    AcsiIDinfo* acsiIdInfo = scsi->getAcsiIDinfo();
    uint8_t enabledIDbits = acsiIdInfo->enabledIDbits;

    if(hwConfig.hddIface == HDD_IF_CART) {          // cartridge: no IDs - the device takes any, handleAcsiCommand() maps them
        return 0xff;
    }

    if(hwConfig.hddIface == HDD_IF_SCSI) {          // SLM printers are ACSI only - don't answer on their IDs on SCSI
        enabledIDbits &= ~acsiIdInfo->slmIDbits;
    }

    if(hwConfig.hddIface != HDD_IF_SCSI) {          // not SCSI? Don't change anything
//        logHdd(LOG_DEBUG, "HddClient::getIdBits() -- we're running on ACSI");
        return enabledIDbits;
    }

    // if we're on SCSI bus, remove ID bits if they are used for SCSI Initiator on that machine (ID 7 on TT, ID 0 on Falcon)
    switch(hwConfig.scsiMachine) {
        case SCSI_MACHINE_TT:                       // TT? remove bit 7
//            logHdd(LOG_DEBUG, "HddClient::getIdBits() -- we're running on TT, will remove ID 7 from enabled ID bits");

            enabledIDbits = enabledIDbits & 0x7F;
            break;

        //------------
        case SCSI_MACHINE_FALCON:                   // Falcon? remove bit 0
//            logHdd(LOG_DEBUG, "HddClient::getIdBits() -- we're running on Falcon, will remove ID 0 from enabled ID bits");

            enabledIDbits = enabledIDbits & 0xFE;
            break;

        //------------
        default:
        case SCSI_MACHINE_UNKNOWN:                  // unknown machine? remove both bits 7 and 0
//            logHdd(LOG_DEBUG, "HddClient::getIdBits() -- we're running on unknown machine, will remove ID 7 and ID 0 from enabled ID bits");

            enabledIDbits = enabledIDbits & 0x7E;
            break;
    }

    return enabledIDbits;
}

void HddClient::saveHwConfig(void)
{

}

void HddClient::extractInterfaceInfo(uint8_t xilinxInfo)
{
    THwConfig hwConfigOld = hwConfig;

    switch(xilinxInfo) {
        // GOOD
        case 0x41:  hwConfig.version        = 4;                        // v.4
                    hwConfig.hddIface       = HDD_IF_ACSI;              // HDD int: ACSI
                    break;

        // GOOD
        case 0x42:  hwConfig.version        = 4;                        // v.4
                    hwConfig.hddIface       = HDD_IF_SCSI;              // HDD int: SCSI
                    break;

        case 0x43:  hwConfig.version        = 4;                        // v.4
                    hwConfig.hddIface       = HDD_IF_CART;              // HDD int: cartridge port (ce_pico_cart)
                    break;
    }

    // if the HD IF changed (received the 1st HW info) and we're on SCSI bus, we need to send the new (limited) SCSI IDs to Hans, so he won't answer on Initiator SCSI ID
    if((hwConfigOld.hddIface != hwConfig.hddIface) && hwConfig.hddIface == HDD_IF_SCSI) {
        hwConfig.changed = true;
        logHdd(LOG_DEBUG, "Found out that we're running on SCSI bus - will resend the ID bits configuration to Hans");
    }

    // compare fields, not memory (struct padding is not guaranteed to be copied by 'hwConfigOld = hwConfig')
    if(hwConfigOld.version != hwConfig.version || hwConfigOld.hddIface != hwConfig.hddIface) {    // config changed? save it
        hwConfig.changed = true;
    }
}

void HddClient::reloadDrivesRaw(void)
{
    scsi->findAttachedDisks();
}

void HddClient::reloadDrivesTranslated(void)
{
    translated->findAttachedDisks();
}
