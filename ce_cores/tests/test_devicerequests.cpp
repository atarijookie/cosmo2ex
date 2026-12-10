/*
    Tests of per-device web UI requests (screenshot, ST reset) - deviceRequestSet() / Take() / Peek() from misc/global.cpp
*/
#include <string>

#include "doctest.h"

#include "misc/global.h"

TEST_CASE("device requests go only to their own device and are taken once")
{
    deviceRequestTake("AABBCC000001", 0xff);
    deviceRequestTake("AABBCC000002", 0xff);

    deviceRequestSet("aa:bb:cc:00:00:01", DEVREQ_SCREENSHOT);   // web may send lower case / colons
    deviceRequestSet("AABBCC000001", DEVREQ_RESET_WARM);

    CHECK(deviceRequestPeek("AABBCC000002") == 0);              // other device gets nothing
    CHECK(deviceRequestPeek("AABBCC000001") == (DEVREQ_SCREENSHOT | DEVREQ_RESET_WARM));   // peek doesn't clear

    CHECK(deviceRequestTake("AABBCC000001", DEVREQ_RESET_ANY) == DEVREQ_RESET_WARM);
    CHECK(deviceRequestPeek("AABBCC000001") == DEVREQ_SCREENSHOT);   // screenshot stays
    CHECK(deviceRequestTake("AABBCC000001", DEVREQ_SCREENSHOT | DEVREQ_RESET_ANY) == DEVREQ_SCREENSHOT);
    CHECK(deviceRequestTake("AABBCC000001", 0xff) == 0);        // taken only once
}

TEST_CASE("the last reset request wins, unknown mac is ignored")
{
    deviceRequestTake("AABBCC000003", 0xff);

    deviceRequestSet("AABBCC000003", DEVREQ_RESET_COLD);
    deviceRequestSet("AABBCC000003", DEVREQ_RESET_WARM);
    CHECK(deviceRequestTake("AABBCC000003", DEVREQ_RESET_ANY) == DEVREQ_RESET_WARM);

    deviceRequestSet("", DEVREQ_RESET_COLD);
    CHECK(deviceRequestPeek("") == 0);
}
