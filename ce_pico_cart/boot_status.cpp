#include <Arduino.h>

#include "defs.h"
#include "utils.h"
#include "boot_status.h"

static volatile uint8_t bsCode = BOOTST_STARTING;
static uint8_t bsOwnIp[4];
static uint8_t bsHostIp[4];

void bootStatusSet(uint8_t code, const uint8_t* hostIp)
{
    if(hostIp) {
        memcpy(bsHostIp, hostIp, 4);
    }

    if(bsCode != code) {
        debug("boot status: %d\n", code);
    }

    bsCode = code;
}

void bootStatusSetOwnIp(const uint8_t* ip)
{
    memcpy(bsOwnIp, ip, 4);
}

uint8_t bootStatusGet(uint8_t* ownIp, uint8_t* hostIp)
{
    memcpy(ownIp, bsOwnIp, 4);
    memcpy(hostIp, bsHostIp, 4);
    return bsCode;
}
