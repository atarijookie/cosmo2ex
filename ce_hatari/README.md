# ce_hatari - CosmosEx device in the Hatari emulator

Goal: a modified Hatari build in which the CosmosEx device is attached (ACSI / SCSI, later the cartridge port) and talks
to the real CE host service. That lets CE_DD and friends be tested on any TOS version, with the debugger, exception
dumps and screenshots, without swapping real machines. It catches driver logic and TOS version problems, not
hardware ones (DMA alignment on TT, 030 caches, W6100 quirks, bus timing). Real HW stays the final check.

The Hatari sources are not part of this repo. The plan: `HATARI_COMMIT` pins the version, `patches/` holds the small
hooks into Hatari, and `build.sh` applies them to a clean copy and links `build/cedev_hdd.o` in.

## Status

| step | what | state |
|------|------|-------|
| 1 | firmware built for the host + test without the emulator | done, `ce_dev_test` passes on ACSI and SCSI against the CE host |
| 2 | Hatari ACSI hook, TOS 1.04 ST boots CE_DD | done: TOS 1.02 - 2.06 (ST, Mega ST, STE, Mega STE) and 3.06 TT boot CE_DD over ACSI to the desktop; 2.0x cold boot waits 90 s for the hard disk first (6500 VBLs) |
| 3 | TT / Falcon SCSI (NCR 5380) | done: TOS 3.05 / 3.06 TT and 4.04 Falcon boot CE_DD over SCSI to the desktop, writes work |
| 4 | cartridge port (ce_pico_cart) | done: the cart boots CE_DD from the host on TOS 1.02 - 2.05 and 3.06 TT to the desktop; TOS 2.06 / 4.04: after a warm reset - their cold start memory test would wipe CE_DD, the loader skips it then (ce_pico_cart/readme.md) |
| 5 | test runner: TOS x machine x interface, console text (`--conout 2`), screenshots + crash checks | done: `runner.py` + `tests/boot.matrix` - TOS 1.02 - 4.04 on ACSI, SCSI and cart |

Console text: Hatari already has `--conout 2`. It catches the xconout vector of the console (BIOS device 2, `$57E + 2*4`)
and prints the text to stdout through a minimal VT52 emulation. Everything printed with Cconws / Bconout (CE_DD, STinG,
the boot status sector) ends up in the log without OCR. It misses only text drawn by VDI / GEM, and direct screen writes.
The device debug output goes to `CE_LOG` then, so stdout holds only the Atari's text.

## Hatari side

- `patches/0001-ce-hooks.patch` - the only changes in Hatari, all `#ifdef CE_HATARI`: three hooks in `src/hdc.c`
  (`HDC_Init`, `Acsi_WriteCommandByte`, `Acsi_DmaTransfer`), hooks in `src/ncr5380.c` (init, reset, the COMMAND and
  DATA OUT phase bytes, DMA write allowed for CE), the cartridge bank in `src/cpu/memory.c` and the extra sources +
  objects in `src/CMakeLists.txt`.
- `hatari/ce_hatari.c` - the glue compiled into Hatari.
  - ACSI: collects the command bytes for the IDs the device has enabled (same length rules as the firmware), runs the
    command, then does the DMA / status / IRQ as Hatari's own ACSI emulation does.
  - SCSI (TT, Falcon): the CE IDs are targets on Hatari's NCR 5380 bus, and the device decides the phases - CE
    commands can't be told by the opcode (`00 'C' 'E' ...` has data both ways). Data for the Atari are collected, then
    DATA IN, then STATUS. For a write, the device announces the count (`DMA_write_startWithCount()`) and is paused
    (`CE_DEV_DATA_OUT`): the bus goes to DATA OUT, the Atari runs its DMA / PIO, and with the last byte the device
    goes on (`ceDevResume()`). New selection or bus reset meanwhile drops the command (`ceDevAbort()`).
  - Commands for other IDs go to Hatari as before, so Hatari's own `--acsi` / `--scsi` images still work.
  - Cartridge: a memory bank replaces the cartridge ROM at $FA0000 - $FBFFFF, every read goes to the cart device
    (`include/ce_cart.h`): ROM4 reads give its window (boot loader, reply block, data, IKBD block), ROM3 reads are the
    command words. When the Atari reads the reply token after sending a frame, the read waits till the device replied
    (`CE_CART_WAIT` ms at most, default 10000) - so the host round trip costs no emulated time and the Atari's
    timeouts can't fire because the emulation runs faster than real time.
- At start, Hatari waits (up to `CE_WAIT_CONNECT` ms, default 5000) till the device is connected and has the ID config
  from the host. Without the config the device would answer its default ID 0.

Hatari environment: `CE_DEVICE=acsi`, `scsi` or `cart` turns the device on (without it Hatari is unchanged), `CE_TRACE=1` logs
each command (`[ce-acsi] ID 1: 28 00 00 00 01 00 -> status 00, read 512 B (DMA 0x00181c)`, `[ce-scsi] ...`).

On TT and Falcon, CE_DD doesn't set the boot drive (`setBootDriveAutomatic()` skips it on 030, "4 bombs on driver's
exit"), so the desktop shows C: only - expected. Falcon TOS 4.04 needs ~4000 VBLs to the desktop (~1 min real time).

## How the device code is reused

The firmware files are compiled as they are, straight from `../ce_pico_hdd`:
`connection.cpp`, `command_handling.cpp`, `core1_main_loop.cpp`, `ipc.cpp`, `boot_status.cpp`, `bridge.cpp` and
`ce_pico_hdd.ino` (through `src/hdd_main.cpp`). So a change in the firmware is tested here too, after a rebuild.

The cartridge the same way from `../ce_pico_cart`: `connection.cpp`, `cart_protocol.cpp`, `core1_main_loop.cpp`,
`ipc.cpp`, `boot_status.cpp`, `ikbd_cart.cpp` and `ce_pico_cart.ino` (`src/cart_main.cpp`), the boot loader image
(`cart_test_image.h`) included. Replaced: `cart_bus.cpp` + `zz_cart_ram.cpp` by `src/host_cart_bus.cpp` (the window and
the address ring, fed by the emulator), `led.cpp`, `fw_update.cpp`, `sting_net.cpp` by `src/cart_stubs.cpp`; the shim
and `host_utils.cpp` are shared. Result: `build/cedev_cart.o`, MAC `02:ce:ee:00:00:03`.

What's replaced:

- `shim/` - the Arduino core, Pico SDK and Ethernet library parts they use: time, the two cores as two threads, GPIO
  as a table (the variant strap), `queue_t`, TCP / UDP over POSIX sockets.
- `src/host_bus.cpp` - instead of `bridge_acsi.cpp` / `bridge_scsi.cpp` (PIO): hands the command bytes to core 1 and
  passes its DMA transfers and the status byte to the emulator. This is the API for Hatari, see `include/ce_dev.h`.
- `src/host_utils.cpp` - instead of `utils.cpp` (alarms, PIO UART, EEPROM, unique ID). The byte helpers in it are
  copied from `utils.cpp`.
- `src/host_stubs.cpp` - neopixel, IKBD, OTA update, STinG raw network: not emulated (yet).

All of it is linked into one object, `build/cedev_hdd.o`. The firmware globals (`debug`, `settings`, `connected`,
`cmd`, ...) are made local, so they can't clash with Hatari's or the cartridge's; only the `ceDev*` API and the weak
C++ template / inline symbols stay global (the linker merges those of both objects).

The emulated machine stops for the whole command, including the round trip to the host: `ceDevCommand()` returns
when the device sends the status byte. The data transfers are callbacks on the emulator thread. The one exception is
the SCSI DATA OUT pause above (`writeStart` callback, `ceDevResume()`).

## Test runner

```
./runner.py                                  # tests/boot.matrix -> out/<date-time>/<case>/ + summary.txt
./runner.py -k cart                          # only the cases with 'cart' in the name
./runner.py tests/other.matrix -o out/x
```

A matrix line: `name  tos-image  machine  interface  vbls  [; item ; item ...]` (TOS images in `$TOS_DIR`, default
`/shared/tos_images`; a missing image = SKIP). Items: `text` - must be in the console output, `!text` - must not be,
`-driver` - don't expect CE_DD (the default texts below), `@reset N` - warm reset (`reset soft`) at VBL N (the VBLs are
then the whole run), `@input file` - keyboard / mouse script, `@env NAME=value` - environment of the run. A case that hangs (e.g. Hatari waiting in an error dialog - TOS 1.06 / 1.62 on anything but an STE)
fails after `CASE_TIMEOUT` s (default 300); Hatari is killed with it. Each case is one `run.sh`, the cases run one after another (one device
at a time can do the discovery). A case passes when:

- the console text has `Driver            : installed` and `CEPI cookie       : installed` + the extra texts of its line,
- Hatari's log has no CPU halt (double bus / address error),
- TOS didn't crash: the long at `$380` isn't `$12345678` (TOS writes it with the registers when it shows bombs) - the
  registers it saved go to `crash.txt`,
- the screenshot exists (the emulation got to the end).

Each case dir has `conout.txt`, `screen.png`, `hatari.txt` (log, command trace, registers + `$380-$3f0` at the end),
`ce.txt` (device debug output), `crash.txt` on a TOS crash. Exit code 1 when a case failed. The whole boot matrix takes
~2.5 minutes (Falcon runs with `--dsp none`).

## Keyboard and mouse input (CE_INPUT)

`CE_INPUT=<file>` (in a matrix line: `@input <file>`, relative to the matrix) plays a script of key presses, mouse
moves, clicks and screenshots - e.g. a key at CE_DD's boot drive prompt, or clicking through the GEM desktop. Lines are
`<vbl> <action>`; an action waits for the one before it, so `0 <action>` lines run one after another. Full list in
`hatari/ce_input.c`:

```
200  key c               # press + release (letter / digit, or ST scan code: 0x1c Return, 0x39 Space)
0    type hello          # several keys
1200 mouse 116 28        # pointer to x, y (Atari pixels) - goes round the menu bar, GEM opens menus on hover
0    dclick              # also: click, rclick, down / up (drag), move dx dy
0    wait 60
0    shot c_window.png   # screenshot of a freshly drawn frame, into the case dir
0    hatari-debug m $2882 4   # any Hatari remote control command
```

Positions: Hatari's screenshots are 2x with borders - in ST low res Atari x = (png x - 96) / 2, y = (png y - 58) / 2.
Where GEM has the pointer: line-A GCURX / GCURY at line-A base - $25A / - $258 (TOS 1.04 low res: base $2ADC). Moves
are 1:1, at most 120 pixels a VBL (one IKBD packet). Example: `tests/input/bootkey_c.txt` (case `st-104-bootkey`).

## Build and run

```
./build.sh                                                     # docker needed; first run ~2 min
./run.sh /shared/tos_images/tos104uk.img st out/tos104 acsi    # -> out/tos104/conout.txt, screen.png, hatari.txt, ce.txt
./run.sh /shared/tos_images/tos306.img tt out/tt306 scsi
./run.sh /shared/tos_images/tos104uk.img st out/cart104 cart 2000
```

Changing the Hatari hooks: edit `build/hatari-src`, `./build.sh`, then `./build.sh --save-patch`. A new Hatari version:
change `HATARI_COMMIT`, `./build.sh --clean-src` - if the patch doesn't apply anymore, fix it there and save it again.

The device alone, without Hatari:

```
make
build/ce_dev_test acsi 2>log.txt      # or: scsi
build/ce_cart_test 2>log.txt          # the cartridge
```

The test reads the boot status sectors before the connection, waits for the connection to the CE host (discovery
broadcast + TCP, as the real device), then sends TEST UNIT READY / INQUIRY / READ CAPACITY / READ sector 0 to each
enabled ID. It doesn't write anything.

`ce_cart_test` plays the Atari side of the cartridge protocol through `ceCartRead()`: signature, ECHO and BOOT_STATUS
before the connection, then the host's TEST_READ of 512 B / 60000 B (MORE parts) and TEST_WRITE of 512 B / 100000 B
(NEED_DATA parts) - test commands of the translated drive which check the data and touch no disk.

## Configuration (environment)

| variable | meaning | default |
|----------|---------|---------|
| `CE_HOST` | CE host IP - discovery is sent to it (unicast) instead of the broadcast | broadcast |
| `CE_MAC` | MAC of the emulated device - the host keeps the config (IDs, drives) per MAC | `02:ce:ee:00:00:01` ACSI, `...:02` SCSI |
| `CE_IDS` | enabled IDs before the host sends its config (hex mask) | `01` |
| `CE_IP` | own IP to use | first non-loopback IPv4 |
| `CE_LOG` | debug output to this file | stderr |
| `CE_DEBUG` | `0` = no debug output | on |

Not emulated on the cartridge: STinG raw network (`sting_net.cpp`, W6100 MACRAW), firmware update.

Limitation: the host answers the discovery to UDP port 7201 of the sender's IP, so only one emulated device per machine
can do discovery at a time.
