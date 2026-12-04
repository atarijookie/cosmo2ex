// vim: expandtab shiftwidth=4 tabstop=4
#include <mint/sysbind.h>
#include <mint/osbind.h>
#include <mint/basepage.h>
#include <mint/ostruct.h>
#include <support.h>

#include <stdint.h>
#include <stdio.h>

#include "../libacsiscsi/acsi.h"
#include "../libacsiscsi/hdd_if.h"
#include "../libacsiscsi/mutex.h"
#include "../libacsiscsi/find_ce.h"
#include "../libacsiscsi/stdlib.h"

#include "ce_dd_prg.h"
#include "xbra.h"
#include "translated.h"
#include "gemdos.h"
#include "bios.h"
#include "main.h"
#include "ikbd_emu.h"

/*
 * CosmosEx GEMDOS driver by Jookie, 2013-2024
 * GEMDOS hooks part (assembler and C) by MiKRO (Miro Kropacek), 2013
 */

// ------------------------------------------------------------------
// init and hooks part - MiKRO
typedef void  (*TrapHandlerPointer)( void );

extern void gemdos_handler( void );
extern TrapHandlerPointer old_gemdos_handler;
int32_t (*gemdos_table[256])( void* sp ) = { 0 };
int16_t useOldGDHandler = 0;								// 0: use new handlers, 1: use old handlers

extern void bios_handler( void );
extern TrapHandlerPointer old_bios_handler;
int32_t (*bios_table[256])( void* sp ) = { 0 };
int16_t useOldBiosHandler = 0;								// 0: use new handlers, 1: use old handlers
// ------------------------------------------------------------------
// CosmosEx and Gemdos part - Jookie

uint8_t ce_findId(void);
void ce_initialize(void);
void getConfig(void);
uint8_t setDateTime(void);
void showDateTime(void);
void showInt(int value, int length);
void showAppVersion(void);
int getIntFromStr(const char *str, int len);

void set_longframe(void);
void setBootDriveAutomatic(void);
int  setBootDriveManual(const char *label, int seconds, int storeOnHost);
void setBootDriveSuper(void);
void markCeDrivesInDrvbits(void);
int32_t custom_dsetdrv(void *sp);
static uint16_t bootDriveToSet;
static void bootLineResult(const char *label, const char *text);

#define LABEL_BOOT_WITHOUT  "Boot without CE_DD: "
#define LABEL_BOOT_WITH     "Boot with CE_DD   : "
static void showGemDrives(void);
void msleep(int ms);

void installCEPIcookie(void);

void possiblyFixCurrentDrive(void);

uint16_t dmaBuffer[DMA_BUFFER_SIZE/2];	/* declare as uint16_t buffer to force uint16_t alignment */

uint8_t *pDmaBuffer;

uint8_t deviceID;

uint8_t commandShort[CMD_LENGTH_SHORT] = {         0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, 0, 0};
uint8_t commandLong [CMD_LENGTH_LONG]  = {0x1f, 0xA0, 'C', 'E', HOSTMOD_TRANSLATED_DISK, 0, 0, 0, 0, 0, 0, 0, 0};

uint8_t *pDta;
uint8_t tempDta[45];

uint16_t dtaBuffer[DTA_BUFFER_SIZE/2];
uint8_t *pDtaBuffer;
uint8_t fsnextIsForUs;

/* uint16_t ceDrives; definied in either harddrive_lowlevel.s or bios.c */
uint16_t ceMediach;
uint8_t currentDrive;
uint16_t driveMap;
uint8_t configDrive;
int8_t  storedBootDrive = -1;               // boot drive the user chose last (after CE_DD was loaded), from the host config; -1: none
static uint8_t bootDriveToStore;            // for storeBootDriveOnHost() run through Supexec()

uint16_t tosVersion;

uint8_t setDate;
int year, month, day, hours, minutes, seconds;

extern uint32_t _driverInstalled;              // when the driver is installed, set this variable to non-zero, otherwise the driver RAM will be freed by Mfree()
extern uint32_t _runFromBootsector;			// flag meaning if we are running from TOS or bootsector
uint16_t trap_extra_offset=0;                   // Offset for GEMDOS/BIOS handler stack adjustment (should be 0 or 2)

uint16_t transDiskProtocolVersion;              // this will hold the protocol version from Main App
#define REQUIRED_TRANSLATEDDISK_VERSION     0x0101

void init_screencapture(void);

extern volatile mutex mtx;

#define COOKIEJARSIZE   16
uint32_t ceCookieJar[2 * COOKIEJARSIZE];       // this might be the new cookie jar, if any doesn't exist, or is full

// ------------------------------------------------------------------
int main( int argc, char* argv[] )
{
    //initialize lock
    mutex_unlock(&mtx);

    // write some header out
    Clear_home();
    (void) Cconws("\33p[ Cosmo2ex disk driver  ]\r\n[ by Jookie 2013 - 2026 ]\r\n[        ver ");
    showAppVersion();
    (void) Cconws(" ]\33q\r\n\r\n");

    pDmaBuffer      = (uint8_t *)dmaBuffer;

    tosVersion = getTOSversion();
    
    // initialize internal stuff for Fsfirst and Fsnext
    fsnextIsForUs   = 0;
    pDtaBuffer      = (uint8_t *)dtaBuffer;

    Supexec(set_longframe);

    pDta            = (uint8_t *) &tempDta[0];                 // use this buffer as temporary one for DTA - just in case
    currentDrive    = Dgetdrv();                            // get the current drive from system
    driveMap        = Drvmap();                             // get the pre-installation drive map

    //--------------------------------
    // don't install the driver is CTRL, ALT or SHIFT is pressed
	uint8_t kbshift = Kbshift(-1);

	if((kbshift & 0x0f) != 0) {
        (void) Cconws("CTRL / ALT / SHIFT key pressed, not installing!\r\n" );
		sleep(2);
		return 0;
	}

    //--------------------------------
    // set boot drive and quit if requested by user -- but only if running from bootsector -- purpose: allow games to be launched from floppy
    if(_runFromBootsector) {
        int didSet;

        showGemDrives();
        didSet = setBootDriveManual(LABEL_BOOT_WITHOUT, 2, 0);  // labels at boot: padded to 18 chars, ':' below each other

        if(didSet) {
            sleep(1);
            return 0;
        }

        bootLineResult(LABEL_BOOT_WITHOUT, "no");           // the bar -> "Boot without CE_DD: no"
    }
    //--------------------------------
    (void) Cconws("\33q" );                                  // no empty line - the next line follows right away

	// search for CosmosEx on ACSI bus
	deviceID = findDevice(FIND_DEV_CE);
	hdIf.ceDeviceId = deviceID;         // for the programs using the CEPI cookie

	if(deviceID == DEVICE_NOT_FOUND) {  // not found? quit
		sleep(3);
		return 0;
	}

	// now set up the acsi command bytes so we don't have to deal with this one anymore
	commandShort[0] = (deviceID << 5); 					    // cmd[0] = ACSI_id + TEST UNIT READY (0)

	commandLong[0] = (deviceID << 5) | 0x1f;			    // cmd[0] = ACSI_id + ICD command marker (0x1f)

	// tell the device to initialize
	Supexec(ce_initialize);

    Supexec(getConfig);                                     // get translated disk configuration, including date and time

    if(transDiskProtocolVersion != REQUIRED_TRANSLATEDDISK_VERSION) {       // the current version of and required version of translated disk protocol don't match?
        (void) Cconws("\r\n\33pProtocol version mismatch !\33q\r\n" );
        (void) Cconws("Please use the newest version\r\n" );
        (void) Cconws("of \33pCE_DD.PRG\33q from config drive!\r\n" );
        (void) Cconws("\r\nDriver not installed!\r\n" );
        sleep(2);
        (void) Cnecin();
        return 0;
    }

    if(setDate) {                                           // now if we should set new date/time, then set it
        setDateTime();
        showDateTime();
    }

    Supexec(updateCeDrives);                                // update the ceDrives variable

    initFunctionTable();

    int i;
    for(i=0; i<MAX_FILES; i++) {
        initFileBuffer(i);                                  // init the file buffers
    }

    // either remove the old one or do nothing, old memory isn't released
    if( unhook_xbra( VEC_GEMDOS, 'CEDD' ) == 0L && unhook_xbra( VEC_BIOS, 'CEDD' ) == 0L ) {
        (void)Cconws( "Driver            : installed\r\n" );
    } else {
        (void)Cconws( "Driver            : reinstalled (leak)\r\n" );   // the old copy's RAM stays used
    }

    // and now place the new gemdos handler
    old_gemdos_handler  = Setexc( VEC_GEMDOS,   gemdos_handler );
    old_bios_handler    = Setexc( VEC_BIOS,     bios_handler );

    _driverInstalled = 1;                                   // mark that the driver was installed (and we don't want to Mfree() this RAM)

    //-------------------------------------
    // allow setting boot drive after driver being loaded -- purpose: allow to boot from USB drive / config drive / shared drive
    {
        int didSet;

        Supexec((long (*)(void)) markCeDrivesInDrvbits);
        showGemDrives();
        didSet = setBootDriveManual(LABEL_BOOT_WITH, 1, 1);

        if(didSet) {                                        // if boot drive was set, wait a little
            msleep(500);
        } else {                                            // boot drive was not set, set to config drive if not pressing CTRL SHIFT
            kbshift = Kbshift(-1);

            if( (kbshift & (K_CTRL | K_LSHIFT)) == 0){      // not holding CTRL + SHIFT? Set boot drive - its result replaces the bar
                (void) Cconws("\r" LABEL_BOOT_WITH);
                Supexec(setBootDriveAutomatic);
                (void) Cconws("\33K\r\n");
            } else {
                bootLineResult(LABEL_BOOT_WITH, "- (Ctrl/Shift)");
            }
        }
    }

    //-------------------------------------
    // Screencast / screenshots VBL - always installed, it asks the host every 3 seconds whether it should send screens.
    // IF IT MAKES TROUBLE: comment out the next line - that's all that's needed to disable the VBL and the whole
    // screencast / screenshot functionality (screen.c, screencast.c and screenirq.s then just stay unused in the driver).
    Supexec((long (*)(void)) ikbdEmuInit);  // IKBD emulation through the cartridge - before the VBL that runs it
    Supexec(init_screencapture);
    Supexec(installCEPIcookie);         // install the CEPI cookie


    //-------------------------------------
	// wait for a while so the user could read the message and quit
	sleep(1);

    if(_runFromBootsector == 0) {       // if the prg was not run from boot sector, terminate and stay resident (execution ends here)
        Ptermres( 0x100 + _base->p_tlen + _base->p_dlen + _base->p_blen, 0 );
    }

    // if the prg was run from bootsector, we will return and the asm code will do rts
    return 0;
}

// send INITIALIZE command to the CosmosEx device telling it to do all the stuff it needs at start
void ce_initialize(void)
{
	commandShort[0] = (deviceID << 5); 					                        // cmd[0] = ACSI_id + TEST UNIT READY (0)
	commandShort[4] = GD_CUSTOM_initialize;

    SET_WORD(pDmaBuffer + 0, tosVersion);                                       //  0, 1: store tos version

    uint16_t resolution     = Getrez();
    SET_WORD(pDmaBuffer + 2, resolution);                                       //  2, 3: store current screen resolution

    uint16_t drives         = Drvmap();
    SET_WORD(pDmaBuffer + 4, drives);                                           //  4, 5: store existing drives

	(*hdIf.cmd)(ACSI_WRITE, commandShort, CMD_LENGTH_SHORT, pDmaBuffer, 1);        // issue the command and check the result
}

void getConfig(void)
{
    transDiskProtocolVersion = 0;                                               // no protocol version / failed

	commandShort[0] = (deviceID << 5); 					                        // cmd[0] = ACSI_id + TEST UNIT READY (0)
	commandShort[4] = GD_CUSTOM_getConfig;

	(*hdIf.cmd)(ACSI_READ, commandShort, CMD_LENGTH_SHORT, pDmaBuffer, 1);	    // issue the command and check the result

    if(!hdIf.success || hdIf.statusByte != OK) {                                // failed to get config?
        return;
    }

    configDrive = pDmaBuffer[4];                                                // store config drive letter for later use

    //------
    // get the date/time

    setDate = pDmaBuffer[5];

    year    = (((int) pDmaBuffer[7]) << 8) | ((int) pDmaBuffer[8]);
    month   = pDmaBuffer[9];
    day     = pDmaBuffer[10];

    hours   = pDmaBuffer[11];
    minutes = pDmaBuffer[12];
    seconds = pDmaBuffer[13];


    transDiskProtocolVersion = GET_WORD(pDmaBuffer + 25);   // 25, 26: get the protocol version, so we can do a version matching / pairing

    uint8_t bootDrive = pDmaBuffer[29];                     // 29: the boot drive the user chose last ('A' - 'P'), 0 = none (older host: padding 0)
    storedBootDrive = (bootDrive >= 'A' && bootDrive <= 'P') ? (bootDrive - 'A') : -1;

}

// sets the boot drive (bootDriveToSet) through CE_DD's own Dsetdrv handler, in supervisor mode: it sets TOS's current
// drive AND CE_DD's currentDrive AND tells the host. Calling the old TOS Dsetdrv directly (as before) left currentDrive at
// the drive TOS booted from (A:), so relative paths went to TOS - e.g. TOS 1.0x's AUTO runner Fsfirst("\AUTO\*.PRG")
// found nothing on the CE boot drive and no AUTO program ran.
// the CE drives into _drvbits ($4c2), as HD drivers do with their partitions - CE_DD's Drvmap() hook reports them anyway,
// but some TOS code reads _drvbits directly: TOS 3.01 / 3.05 with only A, B + O there (booted to the config drive) went
// to A: for its desktop files -> "Drive A: is not responding" on a TT without a floppy. Bits are only added, never
// removed (a drive that goes away later stays in _drvbits, as with HD drivers and removable media).
void markCeDrivesInDrvbits(void)
{
    *((volatile uint32_t *) 0x4c2) |= (uint32_t) ceDrives;
}

// It also makes it the boot device, as HD drivers do: _bootdev ($446) = the drive and its bit in _drvbits ($4c2).
// TOS 2.x / 3.x desktop + AES look for their files (NEWDESK.INF, accessories) on _bootdev - with it left at A:, a TT
// with no floppy showed "Drive A: is not responding" after booting from C:. TOS 1.0x runs the AUTO folder only when the
// _bootdev bit is in _drvbits. FreeMiNT takes its system drive from _bootdev.
void setBootDriveSuper(void)
{
    uint16_t drive = bootDriveToSet;
    custom_dsetdrv(&drive);

    *((volatile uint16_t *) 0x446) = drive;                 // _bootdev
    *((volatile uint32_t *) 0x4c2) |= (1UL << drive);       // _drvbits
}

// no key pressed after CE_DD was loaded: the boot drive the user chose last time (if that drive exists now), otherwise the
// config drive when there are no other drives
// prints just the result after the "Boot with CE_DD   : " label (the caller prints the label and ends the line):
// "C (last choice)", "O" (config drive) or "C (unchanged)"
void setBootDriveAutomatic(void)
{
    if(storedBootDrive >= 0 && storedBootDrive < 16) {
        uint32_t drives = ((uint32_t) driveMap) | ceDrives;    // drives before CE_DD + the CE drives

        if(drives & (1 << storedBootDrive)) {
            (void)Cconout(storedBootDrive + 'A');
		    (void)Cconws( " (last choice)" );

            bootDriveToSet = storedBootDrive;
            setBootDriveSuper();
            return;
        }
    }

    // are there any other drives installed besides A+B? don't change boot drive if other drives are present
    if( (driveMap & 0xfffc)==0 ) {                          // no other drives detected

        // do we have this configDrive?
        if( isOurDrive(configDrive, 0) ){
            (void)Cconout(configDrive + 'A');

            bootDriveToSet = configDrive;
            setBootDriveSuper();
            return;
        }
    }

    (void)Cconout(currentDrive + 'A');                      // not changed - the drive TOS booted from
    (void)Cconws( " (unchanged)" );
}

uint8_t setDateTime(void)
{
    uint16_t newDate, newTime;
    uint16_t newYear, newMonth;
    uint16_t newHour, newMinute, newSecond;
    uint8_t res;

    //------------------
    // set new date
    newYear = year - 1980;
    newYear = newYear << 9;

    newMonth = month;
    newMonth = newMonth << 5;

    newDate = newYear | newMonth | (day & 0x1f);

    res = Tsetdate(newDate);

    if(res)                   // if some error, then failed
        return 0;

    //------------------
    // set new date
    newSecond   = ((seconds/2) & 0x1f);
    newMinute   = minutes & 0x3f;
    newMinute   = newMinute << 5;
    newHour     = hours & 0x1f;
    newHour     = newHour << 11;

    newTime = newHour | newMinute | newSecond;

    res = Tsettime(newTime);

    if(res)                   // if some error, then failed
        return 0;
    //------------------

    return 1;
}

void showDateTime(void)
{
    (void) Cconws("Date              : ");  // e.g.: Date              : 2026-10-30, 14:39:02 - just fits 40 columns
    showInt(year, 4);
    (void) Cconout('-');
    showInt(month, 2);
    (void) Cconout('-');
    showInt(day, 2);
    (void) Cconws(", ");
    showInt(hours, 2);
    (void) Cconout(':');
    showInt(minutes, 2);
    (void) Cconout(':');
    showInt(seconds, 2);
    (void) Cconws("\n\r");
}

void showAppVersion(void)
{
    static const char months[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char const *buildDate = __DATE__;

    int year = 0, month = 0, day = 0;
    int i;
    for(i=0; i<12; i++) {
        if(strncmp(months[i], buildDate, 3) == 0) {
            month = i + 1;
            break;
        }
    }

    day     = getIntFromStr(buildDate + 4, 2);
    year    = getIntFromStr(buildDate + 7, 4);

    if(day > 0 && month > 0 && year > 0) {
        showInt(year, 4);
        (void) Cconout('-');
        showInt(month, 2);
        (void) Cconout('-');
        showInt(day, 2);
    } else {
        (void) Cconws("YYYY-MM-DD");
    }
}

int getIntFromStr(const char *str, int len)
{
    int i;
    int val = 0;

    for(i=0; i<len; i++) {
        int digit;

        if(str[i] >= '0' && str[i] <= '9') {
            digit = str[i] - '0';
        } else {
            digit = 0;
        }

        val *= 10;
        val += digit;
    }

    return val;
}

// Adjust GEMDOS/BIOS trap handler offsets
void set_longframe(void)
{
	if(*_longframe != 0) {                // If != 0 then the cpu isn't 68000, so stack frame adjustment required
		trap_extra_offset=2;
    }
}

// "GEM drives        : ABCO" - the drives a boot drive key can select now
static void showGemDrives(void)
{
    uint32_t drives = Drvmap();
    int i;

    (void) Cconws("GEM drives        : ");
    for(i=0; i<16; i++) {
        if(drives & (1 << i)) {
            Cconout('A' + i);
        }
    }
    if((drives & 0xffff) == 0) {                            // e.g. at the cartridge init - TOS has no drives yet
        (void) Cconws("(none)");
    }
    (void) Cconws("\r\n");
}

// tell the host the boot drive the user chose, it stores it for this device and returns it in getConfig on the next start
static void storeBootDriveOnHost(void)
{
	commandShort[0] = (deviceID << 5);
	commandShort[4] = GD_CUSTOM_setBootDrive;
	commandShort[5] = bootDriveToStore;

	(*hdIf.cmd)(ACSI_READ, commandShort, CMD_LENGTH_SHORT, pDmaBuffer, 1);     // result doesn't matter - an older host just doesn't remember it

	commandShort[5] = 0;
}

// the line again: label + text, the rest (the black bar) cleared
static void bootLineResult(const char *label, const char *text)
{
    (void) Cconws("\r");
    (void) Cconws(label);
    (void) Cconws(text);
    (void) Cconws("\33K\r\n");
}

// "label: " + a black bar growing while it waits seconds for a drive letter key of an existing drive -> 1: the boot drive
// was set (and stored on the host when storeOnHost) - the bar is replaced by the letter ("Boot with CE_DD   : C"),
// 0: no (valid) key
int setBootDriveManual(const char *label, int seconds, int storeOnHost)
{
    int i, to;
    to = seconds * 5;

    (void) Cconws(label);
    (void) Cconws("\33p");                                   // inverse - the bar

    for(i=0; i<to; i++) {
        uint32_t gotChar;
        char  key, bootDrive;

        Cconout(' ');
        gotChar = Cconis();

        if(gotChar) {                                       // if some key pressed
            key = Cnecin();
            bootDrive = -1;

            if(key >= 'A' && key <= 'P') {                  // check if it's upper case letter
                bootDrive = key - 'A';
            }

            if(key >= 'a' && key <= 'p') {                  // check if it's lower case letter
                bootDrive = key - 'a';
            }

            if(bootDrive != -1 && (Drvmap() & (1 << bootDrive)) == 0) {     // a letter, but no such drive? keep waiting
                bootDrive = -1;
            }

            if(bootDrive != -1) {                           // got a valid drive letter?
                (void) Cconws("\33q\r");                     // the same line again: label + letter, the bar cleared (ESC K)
                (void) Cconws(label);
                Cconout(bootDrive + 'A');
                (void) Cconws("\33K\r\n" );

                bootDriveToSet = bootDrive;                 // set the drive to the selected drive
                Supexec((long (*)(void)) setBootDriveSuper);

                if(storeOnHost) {                           // remember it - used on the next start when no key is pressed
                    bootDriveToStore = bootDrive;
                    Supexec((long (*)(void)) storeBootDriveOnHost);
                    storedBootDrive = bootDrive;
                }
                sleep(2);
                return 1;
            }
        }

        msleep(200);                                        // no key, wait a while
    }

    (void) Cconws("\33q" );                                  // nothing (valid) pressed: inverse off, the caller replaces the bar
    return 0;
}

void possiblyFixCurrentDrive(void)
{
    uint32_t bd = Dgetdrv();               // get current drive
    uint32_t mask = (1 << bd);             // make mask out of it

    uint32_t drives = Drvmap();            // get available drives

    if((drives & mask) != 0) {          // if the current drive exists, do nothing
        return;
    }

    // if the current drive does not exist, find existing drive and set it
    uint16_t i, drv;
    for(i=0; i<16; i++) {               // go from A: to P:
        drv = (1 << i);                 // create mask out of it

        if((drives & drv) != 0) {       // if drive exists
            Dsetdrv(i);                 // set it
            return;
        }

        Dsetdrv(0);                     // no valid drive found, set A: just in case
    }
}

uint8_t installCookie(uint32_t *cookieJar, uint32_t key, uint32_t value)
{
    uint32_t cookieKey, cookieValue;

    int pos = 0;
    while(1) {                                  // go through the list of cookies
        cookieKey   = *cookieJar++;
        cookieValue = *cookieJar++;

        pos++;

        if(cookieKey != 0) {                    // cookie not empty? skip to next
            continue;
        }
        
        if(cookieKey == 0) {                    // if KEY is zero, it's LAST or EMPTY cookie
            if(cookieValue == pos) {            // it's LAST cookie, if the current position is the same as cookie value - we need to reallocate it (fail for now)
                return FALSE;
            }
        }

        // if got here, we're on EMPTY cookie which is not LAST
        cookieJar -= 2;                         // move 2 DWORDs back
        
        // next cookie - mark as last cookie
        cookieJar[2] = 0;                       // next cookie KEY      = 0 (last cookie)
        cookieJar[3] = cookieJar[1];            // next cookie VALUE    = cookie jar length (copied from current cookie)
        
        // this cookie - the store the new cookie value
        cookieJar[0] = key;
        cookieJar[1] = value;
        
        break;                                  // we're done
    }
    
    return TRUE;                                // success!
}

uint8_t reallocateCookieJar(void)
{
    uint32_t *cookieJarAddr    = (uint32_t *) 0x05A0;
    uint32_t *cookieJarOld     = (uint32_t *) *cookieJarAddr;     // get pointer to current cookie jar

    uint32_t *cookieJarNew     = &ceCookieJar[0];              // get pointer to new cookie jar
    
    uint32_t cookieKey, cookieValue;

    int pos = 0;
    while(1) {                                  // go through the old list of cookies
        // read old cookie
        pos++;

        cookieKey   = *cookieJarOld++;          
        cookieValue = *cookieJarOld++;

        if(cookieKey == 0) {                    // no more cookies? quit, success
            break;
        }
        
        if(pos >= COOKIEJARSIZE) {              // if our new cookie jar is the same size (or smaller) as the old cookie jar, fail
            return FALSE;
        }
        
        // store the old cookie to new cookie jar
        cookieJarNew[0]  = cookieKey;
        cookieJarNew[1]  = cookieValue;
        cookieJarNew    += 2;
    }
    
    // store this to the last used cookie in new cookie jar
    cookieJarNew[0]     = 0;                        // this is the last cookie
    cookieJarNew[1]     = COOKIEJARSIZE;            // and this is the new cookie jar size
    
    *cookieJarAddr      = (uint32_t) &ceCookieJar[0];  // update the pointer to cookie jar
    
    return TRUE;                                    // success!
}

void installCEPIcookie(void)
{
    // get address of cookie jar
    uint32_t *cookieJarAddr    = (uint32_t *) 0x05A0;
    uint32_t *cookieJar        = (uint32_t *) *cookieJarAddr;

    //------------
    // co cookie jar handling - allocation
    if(cookieJar == NULL) {                         // no cookie jar (on old TOS)?
        *cookieJarAddr  = (uint32_t) &ceCookieJar[0];  // use our cookie jar as the new cookie jar
        cookieJar       = (uint32_t *) *cookieJarAddr; // re-read what is the new cookie jar now
        
        ceCookieJar[0]  = 0;                        // key      = 0 (0th item is the last item)
        ceCookieJar[1]  = COOKIEJARSIZE;            // value    = size of cookie jar
    }
    //------------

    uint8_t res;
    res = installCookie(cookieJar, 0x43455049, (uint32_t) &hdIf);  // try to install CEPI cookie

    if(!res) {                                          // if failed to store cookie, that means the current cookie jar is empty
        res = reallocateCookieJar();
        
        if(!res) {                                      // failed to reallocate? quit with error
            (void) Cconws("CEPI cookie       : failed (jar full)\r\n");
            return;
        }
        
        cookieJar = (uint32_t *) *cookieJarAddr;           // re-read the cookie jar position

        res = installCookie(cookieJar, 0x43455049, (uint32_t) &hdIf);  // try to install CEPI cookie
    }

    if(!res) {
        (void) Cconws("CEPI cookie       : failed\r\n");
    } else {
        (void) Cconws("CEPI cookie       : installed\r\n");
    }
}
