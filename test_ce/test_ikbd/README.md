# test_ikbd - IKBD protocol recorder

Part of `ce_tests.tos` (menu `4`). Sends the commands of the IKBD protocol (Atari, 02/26/1985) and records what came
back, in the log format of test_sting / test_filesystem (`common/rec.h`): `=` exact, `~` fuzzy (timing, amounts).
It doesn't decide what's right - run it on a real IKBD (no injector) for the reference, then through the CE IKBD:

    sting_server/sting_diff.py IKBDREAL.LOG IKBDCE.LOG [--fuzzy]

Start: pick the log (`R` real -> `IKBDREAL.LOG`, `C` CE / injector -> `IKBDCE.LOG`, `O` other -> `IKBDTEST.LOG`), then
the part. The log goes to the start drive; started from the read-only config drive it asks for a drive letter.

| part | tests | input |
|---|---|---|
| A automatic (~1 min) | 01-14: RESET, bad 2nd byte, all status inquiries (defaults, after each SET), undocumented inquiries, NOP commands, mouse / joystick modes, threshold, scale, Y origin, disable mouse / joysticks, joystick interrogation / monitoring / fire monitoring, PAUSE / RESUME, time-of-day clock (roll overs, leap years, don't-care digits, invalid values, RESET keeps it), MEMORY READ (ROM exact, RAM fuzzy), absolute position load / clamp, status replies sent back as commands, latency | don't touch anything |
| I keyboard + mouse | 40-47: make / break codes, key held during RESET, relative mouse directions + Y origin + buttons, threshold, buttons as keys, keycode mouse, absolute corners + button action, PAUSE with queued input, disabled mouse | prompts; SPACE ends a step, ESC skips it |
| J joystick | 60-62: events per direction / fire, interrogation while held, monitoring + fire monitoring while held | joystick in port 1 |

While it runs the IKBD interrupt is off and the ACIA is polled (TOS gets no keys). At the end the IKBD is RESET and
the GEMDOS time is written back to the IKBD clock (the clock tests change it). Not tested: 20 MEMORY LOAD and
22 CONTROLLER EXECUTE (can hang the IKBD), 19 joystick keycode mode output (needs a joystick in port 0).

The joystick 0 bits are fuzzy: after a joystick command port 0 is read as a joystick, and a mouse there gives
whatever its lines are.

CE_TESTS.INF line `ikbd <R|C|O>` runs the automatic part without keys (emulator smoke tests - Hatari's IKBD is not
a reference: it doesn't do MEMORY READ or fire monitoring, and some inquiries differ).
