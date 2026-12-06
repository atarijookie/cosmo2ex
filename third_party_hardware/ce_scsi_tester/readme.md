# SCSI tester on the BlueSCSI v2 board

A test tool: a BlueSCSI v2 board with a plain Raspberry Pi Pico (Pico W, Pico 2, Pico 2 W also work) acts as the SCSI
initiator in place of the Atari and tests a SCSI device, mainly the Cosmo2ex SCSI HDD boards (`ce_pico_hdd` SCSI,
`ce_bluescsi`). The menu and the results are on the Pico's USB serial port (any terminal, e.g. `picocom /dev/ttyACM0`).

- **status:** builds, never run on HW yet
- written for this project, only the pinout and the electrical behaviour come from the BlueSCSI v2 schematic
  (`hardware/Desktop_50_Pin`, 2023.09a and newer layout), no BlueSCSI firmware code

## Menu

| key | action |
|---|---|
| `s` | bus scan - INQUIRY on IDs 0..6 (the tester is ID 7), vendor / product / revision, parity errors |
| `0`..`6` | target ID for the tests (default 1) |
| `p` | speed test - 20 x 130048 B `TEST_READ`, then 20 x `TEST_WRITE` |
| `r` | reliability test, 500 commands: `TEST_WRITE` / `TEST_READ` alternating, random size 1..254 sectors, random xor |
| `l` | the same until a key is pressed, with statistics every minute |
| `v` | verbose on / off - a line with the details of each failure |
| `b` | the current state of the bus lines |

`TEST_READ` / `TEST_WRITE` are the CE test commands of test 1 of `ce_tests` (the same 12-byte CDB the TT sends), so the
target must be connected to the CE host. The read data is checked here (with the parity of every byte), the written
data by the host (status E_CRC on a mismatch, the details are in the host's `core_hdd.log`).

Progress: `*` OK, `c` bad data, `p` data OK but parity errors, `s` bad status, `l` short transfer, `_` timeout,
`f` unexpected bus free, `S` selection failed. The summary counts the read bit errors per data line (read as 1 where
0 was expected and the other way), so a bad line shows up. There are no retries - every failure counts.

## Hardware setup

- BlueSCSI jumpers for initiator mode - both switch hardware, not just a setting:
  - **J10 in the `Initiator` position** - the GPIO which reads SEL as a target reads C/D instead
  - **J11 `Initiator` closed** - connects the board's ACK driver to the bus (open = the target never sees ACK)
  - set them back (J10 `Target`, J11 open) before using the board as a disk again - with J11 closed it drives ACK
- termination on both ends of the cable: BlueSCSI `TRM_ON`, and the terminator of the tested board (JP201 on the
  `v40_pico_hdd` boards). Both terminators are powered by their own boards, TERMPWR isn't needed.
- the 50-pin cable straight between the two boards; the Pico's USB to the PC (power + console), the tested board
  powered as usual and connected to the CE host
- SD card: not used

## Notes

- the bus is bit-banged (SIO), no PIO: around 1.5 - 3 MB/s, so the speed test shows the tester's limit as much as the
  target's
- no arbitration, no ATN (the board has no ATN output) - SCSI-1 style selection like the TT
- no RST output on the board either: after a failure the tester answers the target's requests with dummy bytes until it
  releases BSY (max 3 s); "BUS STUCK" means a reset / power cycle of the target
- builds: `firmware/build.sh third_party_hardware/ce_scsi_tester` -> `firmware/out/ce_scsi_tester_BLUESCSI-PICO.uf2`
  (Pico / Pico W) and `..._BLUESCSI-PICO2.uf2` (Pico 2 / Pico 2 W). Not in the default build list / releases.
  Arduino IDE settings at the top of `ce_scsi_tester.ino`.
