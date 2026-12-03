# ce_pico_cart - TODO

CosmosEx drive over the Atari **cartridge (ROM) port**: board `devices/v40_pico_cart` (SidecarT-style shared bus, W6100-EVB-Pico),
Pico firmware in this folder, Atari side in `libacsiscsi` (new `IF_CART`) + a cartridge boot loader.

Target: ST / STE / Mega ST(E) first. TT / Falcon only "should be possible": every Atari routine that reads data or the
token from the cartridge window flushes the 030 data cache (`clearCache030`), so it can be tried later.

The SidecarT projects (`/shared/third_party_projects/atarist-sidecart-*`) are **GPL-3** - use them only as a reference for
how it works, write our own code (the same way `ce_bluescsi` relates to BlueSCSI).

## Board pinout (v40_pico_cart)

| GPIO | signal |
|---|---|
| GP0-GP15 | RW0-RW15 - shared bus: address in (/READ low) or data out (/WRITE low); RW0 = /UDS, RW1-15 = A1-A15 |
| GP16-GP21 | W6100 (on the module) |
| GP22 | /ROM4 (in) |
| GP26 | /ROM3 (in) |
| GP27 | /READ - OE of the address buffers (out, 10k pull-up) |
| GP28 | /WRITE - OE of the data buffers (out, 10k pull-up) |

## Protocol (own, SidecarT-like)

- Atari -> Pico: a word is sent as a byte read of `$FB0000 + word` (ROM3). Frame: magic read, command, payload size,
  random token (2 words), parameters, data words (writes), 16-bit checksum.
- Pico -> Atari: the Pico writes into its RAM that it serves as the ROM3 window: status / data (big endian), then the
  random token at the poll address. The Atari polls the token (timeout by `_hz_200`, not a loop count), then copies.
- ROM4 (`$FA0000`): cartridge header + boot loader; free for data after boot (2nd 64 kB window) - later.

## 1. Pico: bus emulation (first gate)

Written 2026-11-30, **works on a real ST** (2026-12-02): boot test 2 passes without errors (ROM4 + ROM3 words, ROM3 odd +
even bytes), 193 kB/s - the speed of the checking loop, not the bus. See readme.md "Step 1 test".
RAM: `cartWindow` sits at 0x20010000 (the 64 kB alignment wastes ~41 kB below it), ~38 kB heap left.

- [x] project skeleton `ce_pico_cart.ino` (copy of `ce_pico_hdd` without ACSI / SCSI / IKBD / neopixel), board =
      W6100-EVB-Pico; `firmware/compile.sh` entry (not in the `build.sh` default list), device type `CART-W6100-EVB-PICO`
      (EVB-Pico2 later)
- [x] 225 MHz (Tools menu, `cart_bus.cpp` refuses < 200 MHz); debug output on USB serial (`LOG_USB`), status on the LED
- [x] the W6100 SPI works at 225 MHz (the host link runs fine)
- [x] PIO program `cart_bus.pio`: edge SMs for /ROM3 + /ROM4 -> IRQ, bus SM: /READ L, settle, `jmp pin` (/ROM4) picks the
      window base in X or Y, `in pins 16`, /READ H, pindirs out, /WRITE L with the DMA word, held till the ROM select ends
- [x] 2 DMA channels chained (address -> lookup -> TX FIFO), DMA bus priority up, `cartWindow` 2 x 64 kB, 64 kB aligned
- [x] core 1 sets up the bus (then only IPC housekeeping), core 0 the network
- [x] test cartridge `cart_image/cart_test.s` (CA_INIT before disk boot + CARTTEST.TOS on the desktop): word / odd byte /
      even byte checks of a pattern in ROM3 + ROM4, error count + 1st error, read speed
- [x] run it on a real ST (1st run: all ROM3 reads came from the ROM4 window - with autopull on, the 2nd `pull` was a
      no-op so Y = X; fixed with `out null, 32`). Scope / `SETTLE` tuning not needed so far
- [x] longer run: `CARTTEST.TOS` from the desktop, 16 passes OK (2026-12-02); other machines (STE, Mega STE) - see 6.
- [x] odd byte reads: the DMA gets an odd address for a 16 bit read (/UDS H) - SidecarT works the same way, check that the
      RP2040 DMA rounds it down (the test's odd byte pass shows it)

## 2. Pico: command receive + reply

**Works on a real ST** (2026-12-02): 24 of 24 ECHO frames OK, bad checksum frame answered, words sent = words seen by
the Pico (33324), odd words arrive; send ~300 kB/s. See readme.md "Step 2 test". Protocol: `cart_protocol.h`.

- [x] every served address goes to a ring (3rd DMA channel `dmaLog`, after the data is on its way - costs the bus cycle
      nothing); core 1 parses it - no IRQ per bus cycle, nothing lost or doubled when core 1 is late (< ~2 ms)
- [x] commands only through ROM3, replies only through ROM4 (block at $FA4000, data $FA4200 - $FAFFFF, 47.5 kB): the
      Atari's polls and copies never get into the parser
- [x] frame: magic (2 words), cmd, token (2 words), n, payload, checksum; dropped after 100 ms without a word
- [x] reply: status + length, then the token (low word, then high word); payload stored straight into the reply data area
- [x] bad checksum -> PROTO_ST_BAD_CHECKSUM (the Atari retries), too long -> PROTO_ST_TOO_LONG
- [x] test commands NOP, ECHO, INFO (Pico counters); Atari test in `cart_image/cart_test.s` (small + 16 kB ECHO frames,
      send / read speed, bad checksum frame, counters)
- [x] run it on a real ST (1st run: many bad frames - the ring reader took slots the DMA hadn't written yet; fixed by
      clearing consumed slots, 0 = not written yet)
- [x] odd command words arrive (INFO `odd` > 0) - the DMA's read address keeps bit 0 (/UDS)
- [x] read / copy speed of the reply window (2327 / 1422 kB/s) (the first per-frame timing was too coarse, 3200 kB/s was wrong) - now
      16 x 16 kB timed as one block, read only and copied to RAM
- [x] longer run from the desktop (500 + 32 frames) - all OK (2026-12-02)
- [x] ROM3 window freed (see STinG below)
- [x] `PROTO_CMD_CE` (cart_protocol.h): payload = CDB length + 14 CDB bytes (ACSI form, ID in byte 0) + the write data;
      the Pico passes the CDB to the host like the ACSI bridge (core 0, ATN_ACSI_COMMAND), keeps the write data till the
      host asks for it (DATA_WRITE, in any parts - zeros past what the Atari sent), collects the read data in the reply
      area, replies on the status byte (SCSI status at +14 of the reply block)
- [x] not connected / ID not enabled / no answer from the host in 3 s / still busy -> own protocol status, fast
- [x] no command_handling / bridge copy needed - core 0 (connection.cpp) is unchanged, core 1 gets the host messages
      in `cartProtocolHostMessage()`; write data goes out non blocking, so the address ring keeps being read
- [x] max per command: read 47.5 kB (95 sectors), write 48624 B (94 sectors) - bigger ones split by the driver
- [x] reports itself to the host as ACSI (0x41) - host unchanged
- [x] test: `ceTest` in cart_test.s - TEST_READ / TEST_WRITE of the translated drive (no disk access)
- [x] run it on a real ST with the host
- [x] boot status (not connected yet) for the cartridge loader - PROTO_CMD_BOOT_STATUS, step 5
- [x] STinG raw network (2026-12-02, builds, not run): ROM3 has no RAM of its own any more (base 0x20000000, only read)
      - 64 kB freed; window + address ring in .uninitialized_data (after .bss, no alignment padding) - heap 64 kB;
      sting_net.cpp + its core 0 hooks back; RAW_NET commands work without the host. CE_ETH.STX / .XIF: hdd_if_typeOf()
      in libacsiscsi tells IF_CART from CE_DD's hdIf, scan tries the cartridge first
- [x] ce_fakesting/cecmd.c and ce_browser_prg/brw.c: hdd_if_typeOf() (via Supexec) + try IF_CART first - builds, not run
- [x] fake STinG (CE_STING.PRG, host network) over the cartridge: test_sting all tests on ST TOS 1.02, 2026-12-02 -
      same as real STinG 1.26 on all 911 exact values except resolve("localhost") (on purpose). Needed a CE_DD fix
      (TOS 1.0x PE_GO path freed the memory of Ptermres programs) and test_sting on the shared buffers (1 MB ST)
- [x] real STinG 1.26 + CE_ETH.STX on ST TOS 1.02 (2026-12-02): ping from the LAN works, test_sting A = TT reference on
      910 of 911 exact values (2024 cibafter: connection already gone after TCP_close(.., 0) on the slower ST - timing),
      FTP download (menu D, 4 MB to C:) ~70 kB/s (TT with ACSI: 97 kB/s). Needed the CE_DD TOS 1.0x Pexec fix.
- [ ] CARTTEST bus test (ROM3 now only timed)
- [x] own interface type (2026-12-02): the Pico reports DEV_FEATURE_CART (16) + 0x43; ce_cores HDD_IF_CART maps any ID
      in the commands to the CE_DD / TRANSLATED ID (no OFF / SLM check), getIdBits() = 0xFF, features letter "C";
      web UI: no ACSI / SCSI IDs button, GEM Drives / ScreenCast / Update stay; the Pico doesn't check IDs any more;
      libacsiscsi findCE(IF_CART) = one IDENTIFY on ID 0 (no 0 - 7 scan), the boot loader + CARTTEST the same

## 4. Atari: libacsiscsi `IF_CART`

Written 2026-12-02, **builds, not run yet** (libacsiscsi, CE_DD and the other drivers build).

- [x] `IF_CART` in `hdd_if.h`, `hdd_if_select()` case (dmaAlignMask 0 - the CPU copies, any address), `cart_cmd()`
      (`libacsiscsi/cart.c`) as `hdIf.cmdIntern` - the retries / lock wrapper is the same
- [x] `cart_asm.s`: frame sending (ROM3 reads, odd buffers too) and the copy out of the reply area (move.l, odd too)
- [x] transfers bigger than the reply area: protocol extended - read: Pico replies MORE when the area is full, the Atari
      copies + sends CE_CONTINUE; write: Pico replies NEED_DATA when the host wants more than it has, the Atari sends
      CE_DATA with the next part. Pico keeps the host's data in the IPC FIFO meanwhile.
- [x] BUSY (previous command still on the host): the Atari sends it again for up to 4 s; a new command while the Pico
      waits for CONTINUE / DATA drops the old one (the Atari gave up on it)
- [x] **030**: `clearCache030()` before every read of the reply block and before copying (only when `_CPU` is 20 / 30,
      `acsiNeedsCacheFlush()` shared with acsi.c) - not tested, just possible
- [x] `find_ce`: the cartridge first (signature 'CECA' at $FA4008), on any machine, then ACSI / SCSI as before
- [x] CE_DD boots from the cartridge (step 5) and finds the device on the cartridge (2026-12-02)
- [x] FLOCK set for the whole command (all parts), but without waiting for it to be free (acsi_cmd waits - that
      broke the boot: TOS still holds FLOCK when the cartridge starts CE_DD) - without it CE_DD's screencast VBL (another
      program, own mutex) sent TRAN_CMD_SCREENSHOT_CONFIG between the parts of test_acsi's 254 sector reads: the Pico
      dropped the read (retry '1' in test D), and BUSY waits inside the VBL made test E slow (320 kB/s). From VBL
      (forceFlock) BUSY fails at once now. Pico side was fine: 254 sector TEST_READ 122 ms (68 ms of it the ST copying).
- [x] rerun: E 874 kB/s, reads all OK; writes: every ~3rd 254 sector write E_CRC - the host log showed the FW version
      keep-alive (C050 D1C5 0001 ...) at byte 48624 = in the gap between the 1st and 2nd part. Fixed: core 1 sends the
      keep-alive only when no CE command runs (as ce_pico_hdd sends it only in STATE_GET_COMMAND)
- [x] rerun D with that fix (2026-12-02): reads + writes all OK, no bad checksum / drop / ring overflow. 254 sector
      command: read 122 ms on the Pico (68 ms the ST copying) = 874 kB/s on the ST, write 252 ms (189 ms the ST
      sending) = ~330 kB/s - both limited by the 68000 (copy ~1.4 MB/s, one ROM3 read per written word)
- [x] speed work (2026-12-02, not run yet): read data double buffered - 2 halves of 23.75 kB, the Pico fills one while
      the ST copies the other (data offset in the reply block +16); copy with movem.l 48 B blocks; send loop unrolled
      4x (~24 cycles a word). Expected: read ~1.1 - 1.2 MB/s (copy bound), write ~450 - 500 kB/s (one bus cycle a word)
- [x] measured: double buffering OK (CARTTEST CE TEST_READ 32k errors 0 through it); E 1198 kB/s - but with the movem.l
      copy test_acsi D reads were all wrong ('c') and programs loaded through CE_DD crashed. movem.l reads 22 cartridge
      words back to back; move.l only 2 (then RAM cycles) and is fine -> back to the move.l copy (+ data offset).
- [x] measured again with the move.l copy (2026-12-02): E 1200 kB/s, D 3 rows of reads + writes OK, programs from the
      config drive start fine
- [x] movem.l bursts: not pursued (user decision 2026-12-02) - the move.l copy works fine and reaches 1200 kB/s
- [ ] big transfers (MORE / NEED_DATA): copy big files both ways, compare
- [ ] CE programs that touch the DMA chip directly: CE_DD screencast saves / restores the DMA address (harmless here);
      gemdos_rw.c bounces fast RAM buffers through ST RAM (needed for DMA, not for the cartridge - could be skipped)
- [ ] dropped command (the Atari gave up): late host data of it could still come while the next command runs - check
      if this happens in practice

## 5. Atari: boot from the cartridge

Written 2026-12-02, **builds, not run yet**.

- [x] cartridge with 2 entries: `CE_BOOT.TOS` (CA_INIT bit 27 - the boot loader; from the desktop it only says what it
      is) and `CARTTEST.TOS` (the tests of steps 1 - 3, desktop only - no test at boot any more)
- [x] boot loader (cart_image/cart_test.s `bootInit`), as the ACSI boot sector of the translated drive: wait for the
      host (PROTO_CMD_BOOT_STATUS - shows the network state: no cable / DHCP / looking for / connecting to the host),
      find the translated drive's ID (TRAN_CMD_IDENTIFY), read its sector 0 (the host's ce_dd.bs with the 'XX' config),
      Malloc, read sectors 1 - N (level 2 + CE_DD.PRG from the host's config drive), jump to level 2 (A1, A2 as ce_dd.bs)
- [x] Shift held: skip; ESC / Space while waiting for the host or 60 s: boot on without CE_DD
- [x] runs on the ST (2026-12-02) - the host must serve a CE_DD with IF_CART
- [ ] AUTO folder from a CE drive on TOS 1.0x (parked 2026-12-02, experiments reverted): TOS 1.02 runs AUTO only when
      the _bootdev bit is in _drvbits (ROM $FC0C62) - CE_DD never sets it; the boot prompt's Dsetdrv() bypasses CE_DD's
      own currentDrive + the host; TOS' AUTO process calls Pexec(0) in supervisor mode (Super(0)), where CE_DD's manual
      loader crashed TOS and the raw drive loader loaded STING.PRG fine but STinG then got a Malloc() inside its own
      data. Start STING.PRG from the desktop for now. TOS 1.02 ROM dump: /shared/atari_drive_c/TOS.IMG
      2026-12-03: not a cartridge issue - the causes are in CE_DD / TOS 1.0x, so it should be the same over ACSI on old
      STs (not checked there yet). Tracked as a CE_DD item, not part of ce_pico_cart.
- [x] TOS 1.00 / 1.02 Pexec of a program on a CE drive from the desktop / programs: PE_GO from the caller's trap +
      return stub that frees the memory unless Ptermres (gemdos_asm.s callPexecGoOldTos / pgReturnStub) - PE_GO nested
      in CE_DD's handler crashed desktop -> STING.PRG -> TCP.STX. Tested: real STinG from the desktop
- [x] board: made, soldered, fits the cartridge port and works electrically (all the tests above)
- [x] first bring-up: power, the bus test from step 1 (2026-12-02)
- [ ] test on ST, STE, Mega STE (16 MHz + its cache - check whether the cartridge window gets cached), later TT

## Open questions

- one firmware for HDD + cart? Probably not - different board, pins and boot; keep `ce_pico_cart` separate, share code
  by copying from `ce_pico_hdd` / `ce_bluescsi` like `ce_bluescsi` does
- SidecarT hardware support (Pico W, bus on GP6-GP21) = WiFi, only if there is interest

## IKBD emulation through the cartridge (2026-12-02)

- [x] Pico (ikbd_cart.cpp): reports DEV_FEATURE_IKBD, connects to the host's IKBD core like ce_pico_hdd/ikbd.cpp (ALIVE
      marks only - no keyboard wires, the ST can't send commands), parses the IKBD stream into the ROM4 block at $3C00
      (cart_protocol.h: mouse totals, buttons, joysticks, key ring, seq + epoch). The test pattern ends at $3C00 now.
- [x] host: byte 4 of TRAN_CMD_SCREENSHOT_CONFIG = IKBD_EMULATION of the device (off by default)
- [x] web: ikbd.html 'IKBD emulation' checkbox for cartridge devices, /cart/{mac}/settings (cart.go)
- [x] CE_DD (ikbd_emu.c): every VBL, only on the cartridge, when enabled - mouse -> mousevec, joysticks -> joyvec,
      keys -> kbdvec (TOS 2.00+ / EmuTOS), vectors called at IPL 6
- [x] keys on TOS 1.x (2026-12-02, builds, not run): CE_DD tos1Key() - shift state byte, Keytbl() translation, Alt / Ctrl /
      Shift+F rules, the keyboard Iorec, repeat by Kbrate(). Not: key click, Alt+arrows as mouse, Ctrl-Alt-Del, Alt-Help,
      national Alt keys of TOS 1.x
- [x] works on ST TOS 1.02 (2026-12-02): mouse moves, keyboard types
- [ ] still to try: joysticks, keys on TOS 2.06 / EmuTOS (kbdvec path)

## W6100-EVB-Pico2 (2026-12-02)

- [x] build CART-W6100-EVB-PICO2 (RP2350, 225 MHz, 4MB / FS 2MB), in the default build = in releases
- [x] on the ST: test_acsi read + write tests pass, same speed as with the Pico; IKBD emulation (mouse, keys) works
