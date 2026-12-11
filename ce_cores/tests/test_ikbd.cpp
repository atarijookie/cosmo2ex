/*
    Tests of IKBD handling - commands from ST, data from original keyboard, USB joystick reporting.
    A socketpair stands in for the device connection: CE side is registered as client, on the test side the test writes
    what the device would send (tagged bytes) and reads what CE sends back to the ST - same socket, like the real device.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <map>
#include <string>
#include <vector>

#include "doctest.h"

#include "misc/global.h"
#include "misc/settings.h"
#include "misc/debug.h"
#include "chipinterface/chipinterface.h"
#include "ikbd/linuxinput.h"
#include "ikbd/ikbd.h"
#include "ikbd/inputsocket.h"
#include "ikbd/ikbdinputsink.h"
#include "ikbd/inputdevices.h"

#if defined(__linux__)
#include <libevdev/libevdev.h>
#endif

extern std::map<std::string, std::string> dotEnv;   // the loaded .env values, defined in utils.cpp

void handleClients(Ikbd& ikbd, fd_set* pReadfds, ChipInterface* ciIkbd);     // from ikbd/coreikbd.cpp
void processInputFromAttachedDevices(Ikbd& ikbd, fd_set* pReadfds);          // from ikbd/coreikbd.cpp

struct IkbdHarness {
    std::string     settingsDir;
    ChipInterface  *ci;
    Ikbd           *ikbd;
    int             sock[2];        // [0] = test side (device), [1] = CE side, registered as client 0

    IkbdHarness(bool firstJoyIs0 = false) {
        char tmpl[] = "/tmp/ce_test_ikbd_XXXXXX";
        REQUIRE(mkdtemp(tmpl) != NULL);
        settingsDir = tmpl;
        dotEnv["SETTINGS_DIR"] = settingsDir;

        Settings s;
        s.setBool("JOY_FIRST_IS_0", firstJoyIs0);

        REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sock) == 0);

        ci = new ChipInterface(LOGFILE_IKBD, 0, 0, 0);     // no listening socket, just the client table
        ci->clientGetByIndex(0)->fdClient = sock[1];       // device connected as client 0

        ikbd = new Ikbd(ci);
    }

    ~IkbdHarness() {
        delete ikbd;
        ci->clientGetByIndex(0)->fdClient = FD_EMPTY;
        delete ci;

        if(sock[0] >= 0) {
            close(sock[0]);
        }
        close(sock[1]);

        dotEnv.erase("SETTINGS_DIR");
        std::string cmd = "rm -rf '" + settingsDir + "'";
        system(cmd.c_str());
    }

    void deviceSends(uint8_t tag, const std::vector<uint8_t> &bytes) {
        std::vector<uint8_t> framed;
        for(uint8_t b : bytes) {                // device sends TAG + VALUE pairs
            framed.push_back(tag);
            framed.push_back(b);
        }
        REQUIRE(write(sock[0], framed.data(), framed.size()) == (ssize_t) framed.size());

        uint8_t peek;
        while(ikbd->processReceivedCommands(false, sock[1]) > 0) {         // read in pieces of max 128 bytes
            if(recv(sock[1], &peek, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) {      // nothing left to read
                break;
            }
        }
    }

    void stSends(const std::vector<uint8_t> &cmd)       { deviceSends(UARTMARK_STCMD, cmd); }      // ST -> IKBD command bytes
    void keyboardSends(const std::vector<uint8_t> &d)   { deviceSends(UARTMARK_KEYBDATA, d); }     // original keyboard -> ST bytes

    std::vector<uint8_t> sentToSt(void) {
        std::vector<uint8_t> out;
        uint8_t buf[256];
        while(true) {
            ssize_t n = recv(sock[0], buf, sizeof(buf), MSG_DONTWAIT);
            if(n <= 0) {
                break;
            }
            out.insert(out.end(), buf, buf + n);
        }
        return out;
    }

    void usbEvent(int type, int code, int value, bool keyboard = false) {
        input_event e;
        memset(&e, 0, sizeof(e));
        e.type = type;
        e.code = code;
        e.value = value;
        if(keyboard) {
            ikbd->processKeyboard(&e, false);
        } else {
            ikbd->processMouse(&e);
        }
    }

    void joystickButton(int joyNumber, int value) {
        js_event e;
        memset(&e, 0, sizeof(e));
        e.type = JS_EVENT_BUTTON;
        e.number = 0;
        e.value = value;
        ikbd->processJoystick(&e, joyNumber);
    }

    void joystickAxis(int joyNumber, int axis, int value) {
        js_event e;
        memset(&e, 0, sizeof(e));
        e.type = JS_EVENT_AXIS;
        e.number = axis;
        e.value = value;
        ikbd->processJoystick(&e, joyNumber);
    }
};

static std::vector<uint8_t> getYAxisReply(IkbdHarness &h)    // ask 'Y=0 at top or bottom?' and return the status reply
{
    h.sentToSt();                       // drop anything sent before
    h.stSends({0x80 | STCMD_SET_Y_AT_BOTTOM});
    return h.sentToSt();
}

TEST_CASE("ikbd: memory load data is not parsed as commands")
{
    IkbdHarness h;

    h.stSends({STCMD_SET_Y_AT_BOTTOM});
    std::vector<uint8_t> reply = getYAxisReply(h);
    REQUIRE(reply.size() == 8);
    REQUIRE(reply[1] == STCMD_SET_Y_AT_BOTTOM);

    // load 2 bytes, which happen to be the RESET command (0x80 0x01) - must not reset the IKBD state
    h.stSends({STCMD_MEMORY_LOAD, 0x00, 0x80, 0x02, STCMD_RESET, 0x01});

    reply = getYAxisReply(h);
    REQUIRE(reply.size() == 8);
    CHECK(reply[1] == STCMD_SET_Y_AT_BOTTOM);           // RESET would have set Y=0 back to top

    // commands after the loaded data are handled again
    h.stSends({STCMD_MEMORY_LOAD, 0x00, 0x80, 0x01, 0x55, STCMD_SET_Y_AT_TOP});
    reply = getYAxisReply(h);
    REQUIRE(reply.size() == 8);
    CHECK(reply[1] == STCMD_SET_Y_AT_TOP);
}

TEST_CASE("ikbd: memory load is handled even when it arrives in pieces")
{
    IkbdHarness h;

    h.stSends({STCMD_SET_Y_AT_BOTTOM});
    h.stSends({STCMD_MEMORY_LOAD, 0x00, 0x80});        // header not complete yet
    h.stSends({0x03, STCMD_RESET});                     // NUM = 3, 1st data byte
    h.stSends({0x01, STCMD_SET_Y_AT_TOP});              // 2nd + 3rd data byte - look like RESET and 'Y at top'

    std::vector<uint8_t> reply = getYAxisReply(h);
    REQUIRE(reply.size() == 8);
    CHECK(reply[1] == STCMD_SET_Y_AT_BOTTOM);
}

TEST_CASE("ikbd: both-joysticks reply from keyboard stays a 3 byte packet")
{
    SUBCASE("joysticks not swapped - passed through") {
        IkbdHarness h(false);
        h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
        h.sentToSt();

        h.keyboardSends({KEYBDATA_JOY_BOTH, 0x01, 0x82});
        CHECK(h.sentToSt() == std::vector<uint8_t>({KEYBDATA_JOY_BOTH, 0x01, 0x82}));
    }

    SUBCASE("joysticks swapped - port values swapped, header kept") {
        IkbdHarness h(true);
        h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});    // joystick mode - swapping applies
        h.sentToSt();

        // used to become 0xFE 0x01 0x82: a 2-byte joystick packet + 0x82 taken as key press by ST
        h.keyboardSends({KEYBDATA_JOY_BOTH, 0x01, 0x82});
        CHECK(h.sentToSt() == std::vector<uint8_t>({KEYBDATA_JOY_BOTH, 0x82, 0x01}));
    }
}

TEST_CASE("ikbd: joystick reports only the way the ST asked for")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.sentToSt();

    SUBCASE("event reporting mode - change is sent") {
        h.joystickAxis(1, 0, -20000);                   // joy 1 left
        CHECK(h.sentToSt() == std::vector<uint8_t>({KEYBDATA_JOY1, JOYDIR_LEFT}));
    }

    SUBCASE("joysticks disabled - nothing is sent") {
        h.stSends({STCMD_DISABLE_JOYSTICKS});
        h.sentToSt();

        h.joystickAxis(1, 0, -20000);
        CHECK(h.sentToSt().empty());
    }

    SUBCASE("interrogation mode - nothing sent on its own, state is reported when asked") {
        h.stSends({STCMD_SET_JOYSTICK_INTERROG_MODE});
        h.sentToSt();

        h.joystickAxis(1, 1, -20000);                   // joy 1 up
        CHECK(h.sentToSt().empty());

        h.stSends({STCMD_JOYSTICK_INTERROGATION});
        std::vector<uint8_t> reply = h.sentToSt();
        REQUIRE(reply.size() == 3);
        CHECK(reply[0] == KEYBDATA_JOY_BOTH);
        CHECK(reply[2] == JOYDIR_UP);
    }

    SUBCASE("monitoring mode (not supported) - no event packets") {
        h.stSends({STCMD_SET_JOYSTICK_MONITORING, 0x01});
        h.sentToSt();

        h.joystickAxis(1, 0, 20000);
        CHECK(h.sentToSt().empty());
    }
}

TEST_CASE("ikbd: closed connection is reported, so it can be closed")
{
    IkbdHarness h;

    h.stSends({STCMD_SET_Y_AT_TOP});                    // some data first - processed normally

    close(h.sock[0]);                                   // device closed the connection
    h.sock[0] = -1;

    CHECK(h.ikbd->processReceivedCommands(false, h.sock[1]) == -1);         // used to return 0 = 'nothing now' forever
}

TEST_CASE("ikbd: client which closed the connection is removed from clients")
{
    IkbdHarness h;

    int sv[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    ClientInfo *client = h.ci->clientGetByIndex(1);
    client->fdClient = sv[0];                           // connected client in slot 1
    close(sv[1]);                                       // ...which closes its end

    fd_set readfds;
    FD_ZERO(&readfds);
    FD_SET(sv[0], &readfds);                            // select() reports EOF as readable

    handleClients(*h.ikbd, &readfds, h.ci);

    CHECK(client->fdClient == FD_EMPTY);                // closed now - otherwise select() would wake up the loop all the time
    CHECK(h.ci->clientGetByIndex(0)->fdClient == h.sock[1]);    // other client untouched
}

typedef std::vector<uint8_t> Bytes;

TEST_CASE("ikbd: fast relative mouse movement is split, not wrapped around")
{
    IkbdHarness h;
    h.sentToSt();

    h.usbEvent(EV_REL, REL_X, 200);                     // used to be sent as (uint8_t) 200 = -56
    CHECK(h.sentToSt() == Bytes({0xf8, 127, 0, 0xf8, 73, 0}));

    h.usbEvent(EV_REL, REL_X, -300);
    CHECK(h.sentToSt() == Bytes({0xf8, 0x80, 0, 0xf8, 0x80, 0, 0xf8, (uint8_t) -44, 0}));

    h.stSends({STCMD_SET_Y_AT_BOTTOM});
    h.sentToSt();
    h.usbEvent(EV_REL, REL_Y, -128);                    // inverted: +128 - used to overflow back to -128
    CHECK(h.sentToSt() == Bytes({0xf8, 0, 127, 0xf8, 0, 1}));
}

TEST_CASE("ikbd: paused output is queued and sent on resume")
{
    IkbdHarness h;
    h.stSends({STCMD_PAUSE_OUTPUT});
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_A, 1, true);                 // key press while paused
    h.usbEvent(EV_KEY, KEY_A, 0, true);
    CHECK(h.sentToSt().empty());

    h.stSends({STCMD_RESUME});                          // any command resumes
    CHECK(h.sentToSt() == Bytes({0x1e, 0x9e}));

    h.usbEvent(EV_KEY, KEY_A, 1, true);                 // and output works normally again
    CHECK(h.sentToSt() == Bytes({0x1e}));
}

TEST_CASE("ikbd: keycode mouse mode sends cursor keys and stores the deltas")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_MOUSE_KEYCODE_MODE, 2, 3});
    h.sentToSt();

    h.usbEvent(EV_REL, REL_X, 5);                       // 2 steps of 2 units right, 1 unit left over
    CHECK(h.sentToSt() == Bytes({0x4d, 0xcd, 0x4d, 0xcd}));
    h.usbEvent(EV_REL, REL_X, -3);                      // 1 left over + -3 = -2 = 1 step left
    CHECK(h.sentToSt() == Bytes({0x4b, 0xcb}));
    h.usbEvent(EV_REL, REL_Y, 3);                       // 1 step down
    CHECK(h.sentToSt() == Bytes({0x50, 0xd0}));

    h.usbEvent(EV_KEY, BTN_LEFT, 1);                    // buttons are keys 0x74 / 0x75 in keycode mode
    h.usbEvent(EV_KEY, BTN_LEFT, 0);
    CHECK(h.sentToSt() == Bytes({0x74, 0xf4}));

    h.stSends({0x80 | STCMD_SET_MOUSE_KEYCODE_MODE});   // GET reports the stored deltas
    Bytes reply = h.sentToSt();
    REQUIRE(reply.size() == 8);
    CHECK(reply[1] == MOUSEMODE_KEYCODE);
    CHECK(reply[2] == 2);
    CHECK(reply[3] == 3);
}

TEST_CASE("ikbd: relative mouse threshold is applied")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_MOUSE_THRESHOLD, 5, 5});
    h.sentToSt();

    h.usbEvent(EV_REL, REL_X, 3);
    CHECK(h.sentToSt().empty());                        // below threshold - accumulated
    h.usbEvent(EV_REL, REL_X, 3);
    CHECK(h.sentToSt() == Bytes({0xf8, 6, 0}));         // threshold reached - whole movement sent

    h.usbEvent(EV_REL, REL_Y, 2);
    h.usbEvent(EV_KEY, BTN_RIGHT, 1);                   // button change sends also the accumulated movement
    CHECK(h.sentToSt() == Bytes({0xf9, 0, 2}));
}

TEST_CASE("ikbd: absolute mouse position uses the mouse scale")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_ABS_MOUSE_POS_REPORTING, 0x01, 0x00, 0x00, 0xc8});     // max 256 x 200
    h.stSends({STCMD_SET_MOUSE_SCALE, 2, 4});
    h.stSends({STCMD_LOAD_MOUSE_POS, 0x00, 0x00, 0x10, 0x00, 0x10});           // x = 16, y = 16
    h.sentToSt();

    h.usbEvent(EV_REL, REL_X, 5);                       // 5 units / scale 2 = 2 steps (1 unit kept)
    h.usbEvent(EV_REL, REL_X, 1);                       // + kept 1 = 1 more step
    h.usbEvent(EV_REL, REL_Y, 9);                       // 9 / 4 = 2 steps
    CHECK(h.sentToSt().empty());                        // nothing sent on movement in absolute mode

    h.stSends({STCMD_INTERROGATE_MOUSE_POS});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_MOUSE_ABS, 0, 0x00, 16 + 3, 0x00, 16 + 2}));
}

TEST_CASE("ikbd: mouse buttons and joystick fire in mouse mode don't overwrite each other")
{
    IkbdHarness h;                                      // after reset: relative mouse, joystick buttons act as mouse buttons
    h.sentToSt();

    h.usbEvent(EV_KEY, BTN_LEFT, 1);                    // mouse left held
    CHECK(h.sentToSt() == Bytes({0xfa, 0, 0}));

    h.joystickButton(1, 1);                             // joy 1 fire = right button - left must stay pressed
    CHECK(h.sentToSt() == Bytes({0xfb, 0, 0}));

    h.joystickButton(1, 0);
    CHECK(h.sentToSt() == Bytes({0xfa, 0, 0}));         // used to send 0xf8 = left released too

    h.usbEvent(EV_KEY, BTN_LEFT, 0);
    h.sentToSt();

    h.joystickButton(0, 1);                             // joy 0 fire = left button held
    h.sentToSt();
    h.usbEvent(EV_REL, REL_X, 4);                       // mouse move must keep the joystick button pressed
    CHECK(h.sentToSt() == Bytes({0xfa, 4, 0}));
}

TEST_CASE("ikbd: two connected devices don't mix their data")
{
    IkbdHarness h;                                      // device A = client 0
    int b[2];
    REQUIRE(socketpair(AF_UNIX, SOCK_STREAM, 0, b) == 0);
    h.ci->clientGetByIndex(1)->fdClient = b[1];         // device B = client 1
    h.ikbd->clientConnected(1);

    auto bSends = [&](const Bytes &framed) {
        REQUIRE(write(b[0], framed.data(), framed.size()) == (ssize_t) framed.size());
        h.ikbd->processReceivedCommands(false, b[1]);
    };
    auto bReceived = [&]() {
        Bytes out;
        uint8_t buf[256];
        ssize_t n;
        while((n = recv(b[0], buf, sizeof(buf), MSG_DONTWAIT)) > 0) {
            out.insert(out.end(), buf, buf + n);
        }
        return out;
    };

    // tag of A, then a whole command of B, then value of A - used to be one shared buffer = mixed up
    REQUIRE(write(h.sock[0], "\xAA", 1) == 1);
    h.ikbd->processReceivedCommands(false, h.sock[1]);
    bSends({UARTMARK_STCMD, 0x80 | STCMD_SET_Y_AT_BOTTOM});
    REQUIRE(write(h.sock[0], "\x8f", 1) == 1);
    h.ikbd->processReceivedCommands(false, h.sock[1]);

    Bytes replyA = h.sentToSt(), replyB = bReceived();
    CHECK(replyA.size() == 8);                          // each got exactly its own GET reply
    CHECK(replyB.size() == 8);

    // keyboard data of A's own keyboard goes only to A's ST
    h.keyboardSends({0x1e});
    CHECK(h.sentToSt() == Bytes({0x1e}));
    CHECK(bReceived().empty());

    // USB keyboard goes to both
    h.usbEvent(EV_KEY, KEY_A, 1, true);
    CHECK(h.sentToSt() == Bytes({0x1e}));
    CHECK(bReceived() == Bytes({0x1e}));

    h.ci->clientGetByIndex(1)->fdClient = FD_EMPTY;
    close(b[0]);
    close(b[1]);
}

TEST_CASE("ikbd: hotkey key counters don't drift")
{
    IkbdHarness h;
    Settings s;
    bool before = s.getBool("JOY_FIRST_IS_0", false);

    SUBCASE("release without press doesn't make the counter negative") {
        h.usbEvent(EV_KEY, KEY_LEFTCTRL, 0, true);      // e.g. CTRL held when keyboard was found
        h.usbEvent(EV_KEY, KEY_LEFTCTRL, 1, true);      // now CTRL + SHIFT + F11 = swap joysticks
        h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 1, true);
        h.usbEvent(EV_KEY, KEY_F11, 1, true);
        CHECK(s.getBool("JOY_FIRST_IS_0", false) != before);
    }

    SUBCASE("keys held when keyboard goes away don't stay pressed") {
        h.usbEvent(EV_KEY, KEY_LEFTCTRL, 1, true);      // CTRL held, then keyboard unplugged - release never comes
        h.ikbd->deinitDev(INTYPE_KEYBOARD);

        h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 1, true);     // SHIFT + F11 alone must not act as the CTRL + SHIFT + F11 hotkey
        h.usbEvent(EV_KEY, KEY_F11, 1, true);
        CHECK(s.getBool("JOY_FIRST_IS_0", false) == before);
    }
}

static void processDeviceInput(IkbdHarness &h, int index)
{
    fd_set readfds;
    FD_ZERO(&readfds);
    int fd = h.ikbd->getFdByIndex(index);
    REQUIRE(fd >= 0);
    FD_SET(fd, &readfds);
    processInputFromAttachedDevices(*h.ikbd, &readfds);
}

TEST_CASE("ikbd: input device - split events are put together, device is closed on EOF")
{
    IkbdHarness h;
    h.sentToSt();

    int p[2];
    REQUIRE(pipe(p) == 0);
    ikbdDevs[INTYPE_KEYBOARD].fd = p[0];                // pipe in place of evdev keyboard
    ikbdDevs[INTYPE_KEYBOARD].partialLen = 0;

    input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = EV_KEY;
    ev.code = KEY_A;
    ev.value = 1;
    const uint8_t *raw = (const uint8_t *) &ev;
    int half = sizeof(ev) / 2;

    REQUIRE(write(p[1], raw, half) == half);            // first half of event only
    processDeviceInput(h, INTYPE_KEYBOARD);
    CHECK(h.sentToSt().empty());                        // used to be processed as a whole (garbage) event

    REQUIRE(write(p[1], raw + half, sizeof(ev) - half) == (ssize_t) (sizeof(ev) - half));
    processDeviceInput(h, INTYPE_KEYBOARD);
    CHECK(h.sentToSt() == Bytes({0x1e}));               // whole event now - key A pressed

    close(p[1]);                                        // device gone
    processDeviceInput(h, INTYPE_KEYBOARD);             // EOF
    CHECK(h.ikbd->getFdByIndex(INTYPE_KEYBOARD) == -1);
    h.ikbd->closeDevs();
}

TEST_CASE("ikbd: input socket events reach the ST like evdev events, held keys released on disconnect")
{
    IkbdHarness h;
    h.sentToSt();

    IkbdInputSink sink(*h.ikbd);
    InputSocket is(&sink);
    InputClient client;
    client.clear();

    uint8_t keyA[INPUT_EVENT_SIZE]      = {INPUT_EV_KEY, 0, 0, KEY_A, 0, 0, 0, 1};
    uint8_t keyAup[INPUT_EVENT_SIZE]    = {INPUT_EV_KEY, 0, 0, KEY_A, 0, 0, 0, 0};
    uint8_t lshift[INPUT_EVENT_SIZE]    = {INPUT_EV_KEY, 0, 0, KEY_LEFTSHIFT, 0, 0, 0, 1};

    is.processEvent(client, keyA);
    CHECK(h.sentToSt() == Bytes({0x1e}));               // A make
    is.processEvent(client, keyAup);
    CHECK(h.sentToSt() == Bytes({0x9e}));               // A break

    is.processEvent(client, lshift);
    CHECK(h.sentToSt() == Bytes({0x2a}));               // LSHIFT make
    is.releaseAll(client);                              // app disconnected while holding it
    CHECK(h.sentToSt() == Bytes({0xaa}));               // LSHIFT break - not stuck on ST
}

TEST_CASE("ikbd: keyboard joystick - releasing one of two opposite keys keeps the other direction")
{
    IkbdHarness h;
    Settings s;
    s.setBool("KEYBOARD_JOY1", true);                   // joy 1 on cursor keys + RSHIFT (default keys)
    h.ikbd->loadSettings();
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_UP, 1, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, JOYDIR_UP}));
    h.usbEvent(EV_KEY, KEY_DOWN, 1, true);              // both held - last pressed wins
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, JOYDIR_DOWN}));
    h.usbEvent(EV_KEY, KEY_UP, 0, true);                // UP released, DOWN still held - stays DOWN (used to center)
    CHECK(h.sentToSt().empty());
    h.usbEvent(EV_KEY, KEY_DOWN, 0, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, 0}));

    h.usbEvent(EV_KEY, KEY_LEFT, 1, true);
    h.usbEvent(EV_KEY, KEY_RIGHT, 1, true);
    h.usbEvent(EV_KEY, KEY_RIGHT, 0, true);             // RIGHT released, LEFT still held - back to LEFT
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, JOYDIR_LEFT, KEYBDATA_JOY1, JOYDIR_RIGHT, KEYBDATA_JOY1, JOYDIR_LEFT}));
}

TEST_CASE("ikbd: keyboard joystick keys are read from the settings the web UI writes")
{
    IkbdHarness h;
    Settings s;
    s.setString("KEYBOARD_JOY0", "1");                  // as webserver/ikbd.go writes it - no new line
    s.setString("KEYBOARD_KEYS_SETTINGS0", "A%S%D%W%LCTRL");
    h.ikbd->loadSettings();
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_LEFTCTRL, 1, true);          // fire from the web UI keys, not the default LSHIFT
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY0, JOYDIR_BUTTON}));
    h.usbEvent(EV_KEY, KEY_LEFTCTRL, 0, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY0, 0}));

    h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 1, true);         // the default fire key is a normal key now
    CHECK(h.sentToSt() == Bytes({0x2a}));
    h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 0, true);
    h.sentToSt();
}

TEST_CASE("ikbd: keyboard joystick keys stored under the old name are still used")
{
    IkbdHarness h;
    Settings s;
    s.setBool("KEYBOARD_JOY1", true);
    s.setString("KEYBOARD_KEYS_JOY1", "J%K%L%I%SPACE");     // name used before, nothing under KEYBOARD_KEYS_SETTINGS1
    h.ikbd->loadSettings();
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_I, 1, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, JOYDIR_UP}));
    h.usbEvent(EV_KEY, KEY_I, 0, true);
    h.sentToSt();

    s.setString("KEYBOARD_KEYS_SETTINGS1", "LEFT%DOWN%RIGHT%UP%RCTRL");    // the current name wins
    h.ikbd->loadSettings();
    h.usbEvent(EV_KEY, KEY_UP, 1, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY1, JOYDIR_UP}));
    h.usbEvent(EV_KEY, KEY_UP, 0, true);
    h.sentToSt();
    h.usbEvent(EV_KEY, KEY_I, 1, true);                 // old key is a normal key again
    CHECK(h.sentToSt() == Bytes({0x17}));
}

TEST_CASE("ikbd: settings reload releases held keyboard joystick keys and resends the ports")
{
    IkbdHarness h;
    Settings s;
    s.setBool("KEYBOARD_JOY0", true);                   // joy 0 on A S D W + LSHIFT (default keys)
    h.ikbd->loadSettings();
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_W, 1, true);                 // up + fire held
    h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 1, true);
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY0, JOYDIR_UP, KEYBDATA_JOY0, JOYDIR_UP | JOYDIR_BUTTON}));

    s.setBool("KEYBOARD_JOY0", false);                  // web UI turned the keys off while they are held
    h.ikbd->reloadSettings();
    Bytes out = h.sentToSt();
    int lastPort0 = -1;                                 // port 0 ends up centered, fire released
    for(size_t i=0; i+1 < out.size(); i += 2) {
        if(out[i] == KEYBDATA_JOY0) lastPort0 = out[i+1];
    }
    CHECK(lastPort0 == 0);

    h.usbEvent(EV_KEY, KEY_W, 0, true);                 // the release is a normal key now - nothing stuck on the joystick
    CHECK(h.sentToSt() == Bytes({0x91}));
}

TEST_CASE("ikbd: settings reload with JOY_FIRST_IS_0 changed moves held joystick to the other port")
{
    IkbdHarness h(false);
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.joystickAxis(1, 1, -20000);                       // stick held up - on port 1
    h.sentToSt();

    Settings s;
    s.setBool("JOY_FIRST_IS_0", true);
    h.ikbd->reloadSettings();
    Bytes out = h.sentToSt();

    bool gotPort0Up = false, gotPort1Center = false;
    for(size_t i=0; i+1 < out.size(); i++) {
        if(out[i] == KEYBDATA_JOY0 && out[i+1] == JOYDIR_UP) gotPort0Up = true;
        if(out[i] == KEYBDATA_JOY1 && out[i+1] == 0)         gotPort1Center = true;
    }
    CHECK(gotPort0Up);
    CHECK(gotPort1Center);
}

TEST_CASE("ikbd: joystick events and query report the same port, swapped with JOY_FIRST_IS_0")
{
    for(int swapped = 0; swapped <= 1; swapped++) {
        CAPTURE(swapped);
        IkbdHarness h(swapped == 1);
        uint8_t port = swapped ? 0 : 1;                 // 1st USB stick (joystick[1]): port 1 normally, port 0 when swapped

        h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
        h.sentToSt();
        h.joystickAxis(1, 0, -20000);                   // 1st stick left
        CHECK(h.sentToSt() == Bytes({(uint8_t) (port == 0 ? KEYBDATA_JOY0 : KEYBDATA_JOY1), JOYDIR_LEFT}));

        h.stSends({STCMD_SET_JOYSTICK_INTERROG_MODE});
        h.sentToSt();
        h.stSends({STCMD_JOYSTICK_INTERROGATION});      // query must report it on the same port (used to be the other one when swapped)
        Bytes reply = h.sentToSt();
        REQUIRE(reply.size() == 3);
        CHECK(reply[1 + port] == JOYDIR_LEFT);
        CHECK(reply[2 - port] == 0);
    }
}

TEST_CASE("ikbd: swap hotkey applies right away to already connected joysticks")
{
    IkbdHarness h(false);
    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
    h.joystickAxis(1, 1, -20000);                       // stick held up - on port 1
    h.sentToSt();

    h.usbEvent(EV_KEY, KEY_LEFTCTRL, 1, true);          // CTRL + SHIFT + F11 = swap joysticks
    h.usbEvent(EV_KEY, KEY_LEFTSHIFT, 1, true);
    h.usbEvent(EV_KEY, KEY_F11, 1, true);
    Bytes out = h.sentToSt();

    // current state of both ports sent again: port 1 now empty, the held stick now on port 0
    bool gotPort0Up = false, gotPort1Center = false;
    for(size_t i=0; i+1 < out.size(); i++) {
        if(out[i] == KEYBDATA_JOY0 && out[i+1] == JOYDIR_UP) gotPort0Up = true;
        if(out[i] == KEYBDATA_JOY1 && out[i+1] == 0)         gotPort1Center = true;
    }
    CHECK(gotPort0Up);
    CHECK(gotPort1Center);

    h.joystickAxis(1, 1, 20000);                        // same stick moves down - reported on port 0 now (used to stay on port 1 until re-plugged)
    CHECK(h.sentToSt() == Bytes({KEYBDATA_JOY0, JOYDIR_DOWN}));
}

TEST_CASE("ikbd: joystick fire as mouse button follows the port swap")
{
    for(int swapped = 0; swapped <= 1; swapped++) {
        CAPTURE(swapped);
        IkbdHarness h(swapped == 1);                    // after reset: mouse mode, joystick fire = mouse buttons
        h.sentToSt();

        h.joystickButton(1, 1);                         // 1st USB stick fire: port 1 = right button, swapped: port 0 = left button
        CHECK(h.sentToSt() == Bytes({(uint8_t) (swapped ? 0xfa : 0xf9), 0, 0}));
    }
}

#if defined(__linux__)

// evdev device with just these capabilities (no real device behind it)
static struct libevdev *fakeEvdev(std::vector<std::pair<int, int>> codes)
{
    struct libevdev *dev = libevdev_new();
    for(auto &c : codes) {
        libevdev_enable_event_code(dev, c.first, c.second, NULL);
    }
    return dev;
}

TEST_CASE("ikbd: evdev devices are classified by what they can do")
{
    struct {
        const char                          *what;
        std::vector<std::pair<int, int>>    codes;
        int                                 type;
    } cases[] = {
        {"keyboard",            {{EV_KEY, KEY_ESC}, {EV_KEY, KEY_A}, {EV_KEY, KEY_Z}, {EV_KEY, KEY_SPACE}, {EV_KEY, KEY_ENTER}},     INTYPE_KEYBOARD},
        {"mouse",               {{EV_REL, REL_X}, {EV_REL, REL_Y}, {EV_KEY, BTN_LEFT}, {EV_KEY, BTN_RIGHT}},                        INTYPE_MOUSE},
        {"keyboard + touchpad", {{EV_KEY, KEY_ESC}, {EV_KEY, KEY_A}, {EV_KEY, KEY_Z}, {EV_KEY, KEY_SPACE}, {EV_KEY, KEY_ENTER},
                                 {EV_REL, REL_X}, {EV_REL, REL_Y}, {EV_KEY, BTN_LEFT}},                                             INTYPE_MOUSE},  // keys go through processMouse()
        {"power button",        {{EV_KEY, KEY_POWER}},                                                                              -1},
        {"media keys",          {{EV_KEY, KEY_ENTER}, {EV_KEY, KEY_VOLUMEUP}, {EV_KEY, KEY_VOLUMEDOWN}},                            -1},
        {"wheel only",          {{EV_REL, REL_WHEEL}, {EV_KEY, BTN_LEFT}},                                                          -1},
        {"touchscreen",         {{EV_ABS, ABS_X}, {EV_ABS, ABS_Y}, {EV_KEY, BTN_TOUCH}},                                            -1},
    };

    for(auto &c : cases) {
        CAPTURE(c.what);
        struct libevdev *dev = fakeEvdev(c.codes);
        CHECK(evdevInputType(dev) == c.type);
        libevdev_free(dev);
    }
}

TEST_CASE("ikbd: attached device which is not evdev / joystick, or can't be opened, is not used")
{
    IkbdHarness h;

    h.ikbd->deviceAttached("/dev/input/mouse0");            // old mousedev format of an evdev mouse - not used
    h.ikbd->deviceAttached("/dev/input/mice");
    h.ikbd->deviceAttached("/dev/input/event-not-there");   // open fails
    h.ikbd->deviceAttached("/dev/input/js-not-there");

    for(int i=0; i<INTYPE_COUNT; i++) {
        CHECK(h.ikbd->getFdByIndex(i) == -1);
    }
}

#endif

//--------------------------------------------------
// behaviour of real IKBD (STFM, TT) recorded by test_ce/test_ikbd - IKBDREAL_STFM.LOG / IKBDREAL_TT.LOG

TEST_CASE("ikbd: mouse mode inquiries report the current mode with its params")
{
    IkbdHarness h;
    h.sentToSt();

    SUBCASE("relative mode - no params, whatever was asked") {
        for(uint8_t q : {0x88, 0x89, 0x8a}) {
            h.stSends({q});
            CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x08, 0, 0, 0, 0, 0, 0}));
        }
    }

    SUBCASE("absolute mode - maximums") {
        h.stSends({STCMD_SET_ABS_MOUSE_POS_REPORTING, 0x01, 0x3f, 0x00, 0xc7});
        for(uint8_t q : {0x88, 0x89, 0x8a}) {
            h.stSends({q});
            CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x09, 0x01, 0x3f, 0x00, 0xc7, 0, 0}));
        }
    }

    SUBCASE("keycode mode - deltas") {
        h.stSends({STCMD_SET_MOUSE_KEYCODE_MODE, 0x05, 0x07});
        for(uint8_t q : {0x88, 0x89, 0x8a}) {
            h.stSends({q});
            CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x0a, 0x05, 0x07, 0, 0, 0, 0}));
        }
    }
}

TEST_CASE("ikbd: joystick keycode mode inquiry reports its params, also after joysticks were disabled")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_JOYSTICK_KEYCODE_MODE, 1, 2, 3, 4, 5, 6});
    h.sentToSt();

    for(uint8_t q : {0x94, 0x95, 0x99}) {
        h.stSends({q});
        CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x19, 1, 2, 3, 4, 5, 6}));
    }

    h.stSends({STCMD_DISABLE_JOYSTICKS, 0x94});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x19, 1, 2, 3, 4, 5, 6}));

    h.stSends({0x80, 0x01, 0x94});                      // RESET clears them
    CHECK(h.sentToSt() == Bytes({0xf1, KEYBDATA_STATUS, 0x14, 0, 0, 0, 0, 0, 0}));
}

TEST_CASE("ikbd: joystick interrogation is answered in any joystick mode, not when disabled")
{
    IkbdHarness h;
    h.sentToSt();

    h.stSends({STCMD_JOYSTICK_INTERROGATION});          // after reset - event reporting, mouse mode
    CHECK(h.sentToSt().size() == 3);

    h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING, STCMD_JOYSTICK_INTERROGATION});
    CHECK(h.sentToSt().size() == 3);

    h.stSends({STCMD_DISABLE_MOUSE, STCMD_JOYSTICK_INTERROGATION});
    CHECK(h.sentToSt().size() == 3);

    h.stSends({STCMD_SET_JOYSTICK_INTERROG_MODE, STCMD_DISABLE_JOYSTICKS, STCMD_JOYSTICK_INTERROGATION});
    CHECK(h.sentToSt().empty());
}

TEST_CASE("ikbd: loaded absolute position is not clamped to the maximum")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_ABS_MOUSE_POS_REPORTING, 0x01, 0x3f, 0x00, 0xc7});     // max 319 x 199
    h.stSends({STCMD_LOAD_MOUSE_POS, 0x00, 0x02, 0x00, 0x02, 0x00});            // 512, 512
    h.sentToSt();

    h.stSends({STCMD_INTERROGATE_MOUSE_POS});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_MOUSE_ABS, 0, 0x02, 0x00, 0x02, 0x00}));

    h.stSends({STCMD_LOAD_MOUSE_POS, 0x00, 0xff, 0xff, 0xff, 0xff, STCMD_INTERROGATE_MOUSE_POS});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_MOUSE_ABS, 0, 0xff, 0xff, 0xff, 0xff}));
}

TEST_CASE("ikbd: inquiry while paused gets no reply, other commands resume")
{
    IkbdHarness h;
    h.stSends({STCMD_PAUSE_OUTPUT, 0x88});
    CHECK(h.sentToSt().empty());

    h.usbEvent(EV_KEY, KEY_A, 1, true);                 // still paused - queued
    CHECK(h.sentToSt().empty());

    h.stSends({STCMD_RESUME});                          // the queued key, but not the inquiry reply
    CHECK(h.sentToSt() == Bytes({0x1e}));

    h.stSends({STCMD_PAUSE_OUTPUT, STCMD_JOYSTICK_INTERROGATION});     // 16 resumes and is answered
    CHECK(h.sentToSt().size() == 3);
}

TEST_CASE("ikbd: time-of-day clock - set, don't care fields, counting, roll overs")
{
    uint8_t c[6] = {0, 0, 0, 0, 0, 0};

    const uint8_t t1[6] = {0x99, 0x12, 0x31, 0x23, 0x59, 0x58};
    ikbdClockSet(c, t1);
    ikbdClockAddSecond(c);
    ikbdClockAddSecond(c);
    CHECK(Bytes(c, c + 6) == Bytes({0x00, 0x01, 0x01, 0x00, 0x00, 0x00}));     // year roll

    const uint8_t t2[6] = {0x24, 0x02, 0x28, 0x23, 0x59, 0x59};
    ikbdClockSet(c, t2);
    ikbdClockAddSecond(c);
    CHECK(Bytes(c, c + 6) == Bytes({0x24, 0x02, 0x29, 0x00, 0x00, 0x00}));     // leap year

    const uint8_t t3[6] = {0x23, 0x02, 0x28, 0x23, 0x59, 0x59};
    ikbdClockSet(c, t3);
    ikbdClockAddSecond(c);
    CHECK(Bytes(c, c + 6) == Bytes({0x23, 0x03, 0x01, 0x00, 0x00, 0x00}));

    const uint8_t t4[6] = {0x86, 0x04, 0x30, 0x23, 0x59, 0x59};
    ikbdClockSet(c, t4);
    ikbdClockAddSecond(c);
    CHECK(Bytes(c, c + 6) == Bytes({0x86, 0x05, 0x01, 0x00, 0x00, 0x00}));

    const uint8_t t5[6] = {0x20, 0x05, 0x06, 0x07, 0x08, 0x09};
    const uint8_t t6[6] = {0xff, 0xff, 0xff, 0x12, 0xff, 0xff};
    const uint8_t t7[6] = {0x3f, 0xf1, 0xff, 0xff, 0xff, 0xff};
    ikbdClockSet(c, t5);
    ikbdClockSet(c, t6);
    CHECK(Bytes(c, c + 6) == Bytes({0x20, 0x05, 0x06, 0x12, 0x08, 0x09}));
    ikbdClockSet(c, t7);
    CHECK(Bytes(c, c + 6) == Bytes({0x20, 0x05, 0x06, 0x12, 0x08, 0x09}));

    const uint8_t t8[6] = {0x25, 0x13, 0x32, 0x25, 0x60, 0x60};                // valid BCD, out of range - kept, counts on
    ikbdClockSet(c, t8);
    ikbdClockAddSecond(c);
    CHECK(Bytes(c, c + 6) == Bytes({0x25, 0x13, 0x32, 0x25, 0x60, 0x61}));
}

TEST_CASE("ikbd: time-of-day clock - 1B / 1C, kept over RESET")
{
    IkbdHarness h;
    h.sentToSt();

    h.stSends({STCMD_INTERROGATE_TIMEOFDAT_CLOCK});     // power on: zeros
    CHECK(h.sentToSt() == Bytes({KEYBDATA_TIMEOFDAY, 0, 0, 0, 0, 0, 0}));

    h.stSends({STCMD_TIMEOFDAY_CLOCK_SET, 0x20, 0x01, 0x02, 0x03, 0x04, 0x05});
    h.stSends({0x80, 0x01});
    h.sentToSt();
    h.stSends({STCMD_INTERROGATE_TIMEOFDAT_CLOCK});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_TIMEOFDAY, 0x20, 0x01, 0x02, 0x03, 0x04, 0x05}));
}

TEST_CASE("ikbd: joystick monitoring and fire button monitoring send samples from tick()")
{
    IkbdHarness h;

    SUBCASE("joystick monitoring - 2 bytes per sample, every rate * 10 ms") {
        h.joystickAxis(1, 0, -20000);                   // joy 1 left
        h.joystickButton(1, 1);
        uint32_t startMs = Utils::getCurrentMs();
        h.stSends({STCMD_SET_JOYSTICK_MONITORING, 0x01});
        h.sentToSt();

        usleep(45 * 1000);
        h.ikbd->tick();
        uint32_t tookMs = Utils::elapsedMs(startMs);   // busy CI runners (macOS) oversleep a lot
        Bytes out = h.sentToSt();
        if(tookMs <= 190) {
            REQUIRE(out.size() >= 6);
        } else {                                        // > 200 ms behind: no burst, just 1 sample
            REQUIRE(out.size() >= 2);
        }
        CHECK(out.size() <= 42);                       // late tick: at most 200 ms of samples
        CHECK(out.size() % 2 == 0);
        CHECK(out[0] == 0x01);                          // joystick 1 fire
        CHECK(out[1] == JOYDIR_LEFT);                   // joystick 1 in the low nibble

        h.stSends({STCMD_SET_JOYSTICK_EVENT_REPORTING});
        h.sentToSt();
        usleep(30 * 1000);
        h.ikbd->tick();
        CHECK(h.sentToSt().empty());
    }

    SUBCASE("fire button monitoring - bytes of 8 samples of joystick 1 fire") {
        uint32_t startMs = Utils::getCurrentMs();
        h.stSends({STCMD_SET_FIRE_BUTTON_MONITORING});
        h.sentToSt();
        usleep(50 * 1000);
        h.ikbd->tick();
        uint32_t tookMs = Utils::elapsedMs(startMs);   // busy CI runners (macOS) oversleep a lot
        Bytes out = h.sentToSt();
        if(tookMs <= 110) {                             // 557 bytes/s: under the 64 bytes catch-up limit
            CHECK(out.size() >= 20);
        } else {                                        // way behind: no burst, just 1 byte
            CHECK(out.size() >= 1);
        }
        CHECK(out.size() <= 65);
        for(uint8_t b : out) CHECK(b == 0x00);

        h.joystickButton(1, 1);
        h.sentToSt();
        usleep(20 * 1000);
        h.ikbd->tick();
        out = h.sentToSt();
        REQUIRE(!out.empty());
        for(uint8_t b : out) CHECK(b == 0xff);
    }

    SUBCASE("nothing when the original keyboard is there (INJECT mode)") {
        h.keyboardSends({0xf8, 0x00, 0x00});            // a packet from original keyboard -> INJECT
        h.stSends({STCMD_SET_FIRE_BUTTON_MONITORING});
        h.sentToSt();
        usleep(20 * 1000);
        h.ikbd->tick();
        CHECK(h.sentToSt().empty());
    }
}

TEST_CASE("ikbd: RESET is answered with F1 when CE is the only IKBD")
{
    IkbdHarness h;
    h.sentToSt();
    h.stSends({0x80, 0x01});
    CHECK(h.sentToSt() == Bytes({0xf1}));

    h.keyboardSends({0xf8, 0x00, 0x00});                // original keyboard there - it replies itself
    h.sentToSt();
    h.stSends({0x80, 0x01});
    CHECK(h.sentToSt().empty());
}

TEST_CASE("ikbd: button action, threshold and scale replies start with the SET command")
{
    IkbdHarness h;
    h.stSends({STCMD_SET_MOUSE_BTN_ACTION, 0x04, STCMD_SET_MOUSE_THRESHOLD, 7, 9, STCMD_SET_MOUSE_SCALE, 2, 3});
    h.sentToSt();

    h.stSends({0x87});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x07, 0x04, 0, 0, 0, 0, 0}));
    h.stSends({0x8b});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x0b, 7, 9, 0, 0, 0, 0}));
    h.stSends({0x8c});
    CHECK(h.sentToSt() == Bytes({KEYBDATA_STATUS, 0x0c, 2, 3, 0, 0, 0, 0}));
}
