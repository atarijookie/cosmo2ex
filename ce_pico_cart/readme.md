# CosmosEx pico - cartridge port version

CosmosEx drive on the Atari ST **cartridge (ROM) port**: board `devices/v40_pico_cart` (SidecarT-style shared bus,
level shifters, W6100-EVB-Pico or W6100-EVB-Pico2). The plan and its status: [TODO.md](TODO.md).

- **status: steps 1 - 5 work on a real ST** (2026-12-02): the cartridge boots CE_DD from the host, CE_DD finds the
  device on the cartridge (`IF_CART` in libacsiscsi); test_acsi D (254 sector reads + writes) runs without errors,
  E (read speed) 1200 kB/s (read data double buffered on the Pico), writes ~330 - 450 kB/s.
- hold Shift while the ST boots to skip the cartridge boot loader
- the host sees it as its own interface type, the cartridge (features "C", `HDD_IF_CART` in ce_cores): it has no IDs -
  any ACSI ID in a command means the CE device (the host maps it to the CE_DD / translated drive's ID), the web UI shows
  no ACSI IDs page for it, CE_DD finds it with one IDENTIFY instead of scanning IDs 0 - 7
- STinG raw network (`sting_net`, for CE_ETH.STX / CE_ETH.XIF) and IKBD emulation (host keyboard / mouse / joysticks
  passed to TOS by CE_DD, on / off in the web UI IKBD page) - see TODO.md
- based on `ce_pico_hdd` (network, host connection, firmware update over the web UI); the bus code is new
- the SidecarT projects were used only as a reference for how the cartridge bus works (they are GPL-3), no code from them

## Builds

Arduino IDE settings: the top of `ce_pico_cart.ino`. Differences from `ce_pico_hdd`:
- **CPU Speed: 225 MHz (Overclock)** - the bus timing needs it, `cart_bus.cpp` refuses to compile below 200 MHz
- **USB Stack: Pico SDK** - the debug output goes to the USB serial

`firmware/build.sh ce_pico_cart` (also part of the default build and the release) gives 2 firmwares, own device types,
so the web UI update never mixes them with the ACSI / SCSI firmware:
- `ce_pico_hdd_CART-W6100-EVB-PICO.uf2` - W6100-EVB-Pico (RP2040), Board: Raspberry Pi Pico, flash 2MB (FS 512KB)
- `ce_pico_hdd_CART-W6100-EVB-PICO2.uf2` - W6100-EVB-Pico2 (RP2350), Board: Raspberry Pi Pico 2, flash 4MB (FS 2MB),
  CPU Architecture ARM

After changing `cart_bus.pio` run `firmware/pioasm.sh ce_pico_cart`, after changing `cart_image/cart_test.s` run
`python3 cart_image/make_cart_image.py` - both generated headers are committed.

## Debug output and LED

- `LOG_USB` (default, `defs.h`): the USB serial of the module - any terminal, any baud rate
- `LOG_LED`: 115200 8N1 on the LED pin GP25 (a wire soldered to it), the status LED is off then
- LED (GP25): fast blinking = starting / waiting for IP / looking for the host, on = connected to the host,
  N blinks + pause = error N: 1 W6100 not found, 2 no cable, 3 no DHCP, 4 PIO / DMA setup failed

## How the bus works (cart_bus.pio, cart_bus.cpp)

ROM4 (`$FA0000`) and ROM3 (`$FB0000`) are two 64 kB windows in the Pico RAM (`cartWindow`), served without the CPU:

1. `cart_rom_edge` (2 state machines, /ROM4 and /ROM3) sees the falling edge of the ROM select, sets IRQ 4
2. `cart_bus`: bus pins as inputs, /READ L (the address buffers drive RW0..15), waits ~70 ns, reads the address (RW0 =
   /UDS as A0, RW1..15 = A1..A15) with the window base in front of it
3. DMA: that RAM address -> the 16 bit word -> back to the PIO
4. `cart_bus`: /READ H, bus pins as outputs, /WRITE L with the word, holds it till the ROM select goes H, /WRITE H

The 68000 has no wait states on the cartridge port (the GLUE gives DTACK itself), so the word must be on the bus before
the CPU latches it. Unlike SidecarT, the data stays on the bus till the ROM select ends, so only the start matters:
edge detection + settle time + DMA + output. If step 1 shows wrong data at full speed, look at the `SETTLE` delay in
`cart_bus.pio` first (scope: /ROMx falling edge vs /WRITE falling edge).

## Step 1 test

The firmware fills ROM4 with a test cartridge (`cart_image/cart_test.s`) followed by a pattern, and ROM3 with a pattern.

1. Flash the firmware, plug the board into the ST, power the ST on.
2. Before the disk boot the ST prints `CosmosEx cart - bus test (ROM3 + ROM4)` and 2 test passes:
   `pass 1: OK, 1234 kB/s` - or the count of errors with the 1st wrong address, the value read and the value wanted.
   It waits 3 s (or a key) and the boot goes on.
3. From the desktop: open the cartridge drive (if there's no icon for it, add one with `Install Disk Drive`), run
   `CARTTEST.TOS` - 16 passes, then a key.

A pass reads ROM4 (from offset `$2000`) and ROM3 as words, then all the odd bytes of ROM3 (/UDS H - what the command
protocol of step 2 uses) and all the even bytes. The speed is for the 64 kB of ROM3 word reads.

What the errors say:
- nothing printed at all: the cartridge header isn't seen - no bus cycles answered (LED error 4? debug output?), or the
  data comes too late
- the same few bits wrong everywhere: a data line (D0..D15 / RW / IC5 / IC6) or its timing
- errors only at some addresses: an address line (A1..A15 / IC2 / IC3)
- only the odd byte reads fail: the /UDS line (RW0)

## Step 2 test

The same test cartridge runs a protocol test after the bus test (protocol: `cart_protocol.h`):

```
protocol: 24 of 24 ECHO OK, timeouts 0, bad data 0, bad status 0
send 300 kB/s
read 2400 kB/s, copy to RAM 1500 kB/s
bad checksum frame: OK
pico: ok 25, bad chk 1, too long 0, dropped 0, ring full 0, ROM3 w 33000, odd 16000
```
(the numbers are only an example)

- ECHO frames: at boot 20 small (8 - 39 words) + 4 of 16 kB, from the desktop 500 + 32. Each reply is checked word by word.
- send: sending the 16 kB frames (each word one ROM3 read, plus computing the payload)
- read / copy: 16 x 16 kB of the reply window with `move.l`, without stores and copied to RAM (what the driver's copy
  loop gets), timed as one block - a single 16 kB read is shorter than 2 ticks of the 200 Hz timer
- bad checksum frame: must come back as BAD_CHECKSUM, not as a timeout
- pico: the Pico's counters (INFO). `odd` must not be 0 - otherwise bit 0 (/UDS) of the command words gets lost.
  `dropped` / `ring full` should stay 0; `bad chk` 1 is the test frame.

The Pico logs the same counters on the USB serial when they change.

## Step 3 test

Needs the network and a running CE host with the translated drive enabled on some ACSI ID. After the protocol test:

```
CE host IDs: 0:CE 1:-- 2:-- 3:-- 4:-- 5:-- 6:-- 7:--
CE TEST_READ 32k: 600 kB/s, errors 0
CE TEST_WRITE 32k: 250 kB/s, errors 0
```
(the numbers are only an example)

- per ID: `CE` the translated drive (status 00, right data), `--` not enabled on the host, `nc` not connected to the
  host (yet), `to` no reply, `bd` status 00 but wrong data, `pN` other protocol status N, 2 hex digits: SCSI status
- TEST_READ / TEST_WRITE are test commands of the host's translated drive - they don't touch any disk. The read data
  is copied to RAM and checked, the write data is checked by the host. At boot 4 x 32 kB each, from the desktop 16.
- right after power on the Pico may not be connected to the host yet (`nc`) - run CARTTEST.TOS from the desktop then

## Step 4 test - CE_DD over the cartridge

libacsiscsi has an `IF_CART` interface now (`libacsiscsi/cart.c`, `cart_asm.s`), and `findDevice()` looks at the
cartridge first. Until the cartridge boots CE_DD itself (step 5), run it from a floppy:

1. Put `ce_dd_prg/ce_dd.prg` into the AUTO folder of a floppy (or floppy image), boot the ST with the board plugged in
   and connected to the host (the boot test can be skipped with Shift).
2. CE_DD should print `Looking for CosmosEx on CART: 01 <-- found!` and install the translated drives as over ACSI.
3. Use the drives: directory listings, run programs, copy big files both ways (> 48 kB uses the MORE / NEED_DATA parts
   of the protocol) and compare them.

The Pico log (USB serial) shows each command (`cart CE start / end`).

## Step 5 - the cartridge boots CE_DD

The cartridge has 2 programs now: `CE_BOOT.TOS` runs at every boot (before the disk boot), `CARTTEST.TOS` is the test of
steps 1 - 3 (desktop only). At boot:

```
CosmosEx cartridge - ESC: skip
connected to the CE host
CosmosEx: running CE_DD from the host
... (CE Level 2 bootsector, CE_DD's own output: Looking for CosmosEx on CART: 01 <-- found! ...)
```

While the Pico isn't connected yet, the line shows its state (no cable, waiting for IP, looking for / connecting to the
host). ESC or Space - or 60 s - gives up and the ST boots without CE_DD; Shift held at power on skips the loader.

CE_DD comes from the host (`configdrive/drivers/ce_dd.prg`, the same file the ACSI boot sector loads) - it must be a
build with `IF_CART` (libacsiscsi of 2026-12-02 or newer).

### TOS 2.06 / 3.06 / 4.0x: cold start needs a warm reset

- **Cold start on TOS 2.06 (ST / STE / Mega STE), 3.06 (TT) and 4.0x (Falcon): CE_DD is not loaded - a warm reset is
  needed.** These TOS versions run the cartridge init (where the loader runs) *before* their memory test, and the test
  overwrites the RAM from `_membot` up with test patterns. CE_DD loaded there was wiped while its VBL was hooked - the
  machine crashed right after "CEPI cookie installed." (found and traced in Hatari, `ce_hatari/`). So on a cold start
  the loader shows
  `TOS cold start - its memory test would overwrite CE_DD, so it is not loaded. Press RESET (warm start) to load CE_DD.`
  and boots on without it; after a warm reset the test is skipped and CE_DD loads.
- TOS 1.0x, 1.62, 2.05, 3.01 and 3.05 have no such test (2.05 / 3.01 / 3.05 only wait up to 90 s for the hard disk) - CE_DD loads on a
  cold start. 2.02 not checked (taken as without the test).
- How the loader tells (`tosMemTestPending` in `cart_image/cart_test.s`): TOS runs the test while `_hz_200` (200 Hz,
  since power on) is below 80 s (2.06, 3.06), or below the boot delay (4.04: a TOS internal byte at `$A82`, in seconds,
  from the NVRAM, max 80). `_hz_200` keeps counting over a warm reset, so the test is skipped then. The documented
  `memvalid` / `memval2` / `memval3` are already valid at the cartridge init on a cold start too - they can't tell.
  Patched TOS versions (CT60, memory extensions) may have another rule; for TOS 4 the loader takes an implausible `$A82`
  as the maximum (80 s), so it rather asks for a reset than lets it crash. Not 100 %: a patched TOS without the test
  also asks for the reset on a cold start; a warm reset within those 80 s after power on would still run the test.
- In Hatari the cartridge boots CE_DD on all of them (on 2.06 / 4.04 after the warm reset; the TT 3.06 boot is so slow
  there that it gets past the 80 s before the test). On real 030 machines it is
  untested - the bus timing differs from the ST. TT and Falcon have SCSI (the Falcon also IDE), so the cartridge isn't
  their main way to attach CosmosEx anyway.
