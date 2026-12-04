# test_filesystem - GEMDOS filesystem calls, CE drive vs. native TOS

Part of `ce_tests.tos` (menu `2`). It doesn't decide what's right: it records what every call returned
(`common/rec.h`, the same recorder as `test_sting`) into `FS<tos>_<drive>.LOG`, e.g. `FS104_C.LOG`:

```
0301 # *.* attr 0x37 (all but label)     test header
0301 = first 0                           exact value - must be the same on a native TOS drive and on the CE drive
0301 ~ handle 80                         fuzzy value - may differ (handle numbers, free space, dates), never fails
## ...                                   comment
```

Run it once on a native TOS drive (floppy `A:`, or a partition of a normal hard disk driver) and once on the CE drive,
under the same TOS, then compare:

```
./fs_diff.py FS104_A.LOG FS104_C.LOG                  # reference first
./fs_diff.py FS104_A.LOG FS104_C.LOG --mask-archive   # without the archive bit difference (see below)
./fs_diff.py FS104_A.LOG FS206_A.LOG                  # what differs between TOS versions on native drives
```

Everything happens in `X:\FT` of the tested drive (deleted before and after). The log goes to the root of the drive
the app was started from.

## Groups

| key | tests | what |
|-----|-------|------|
| 1 | 01xx | Dsetdrv / Dgetdrv / Drvmap, per drive current path, Dfree |
| 2 | 02xx | Dsetpath / Dgetpath: relative, absolute, `.` / `..`, drive letters, lowercase, to a file, too many `..` |
| 3 | 03xx | Fsfirst / Fsnext: attribute masks, wildcards, exact names, `.` / `..`, DTA contents, nested searches, DTA copies |
| 4 | 04xx | Dcreate / Ddelete / Frename / Fdelete: names, error codes, moves, cross drive, open / read only files |
| 5 | 05xx | Fcreate / Fopen / Fclose / Fread / Fwrite / Fseek - block sizes, TT RAM, 10 files at once (old test, self checking) |
| 6 | 06xx | Fread / Fseek / Fwrite through the CE_DD buffers against a model, edge cases, random sequences (self checking) |
| 7 | 07xx | Fattrib (RO, hidden, folders, bad bits), Fdatime (set / get / after write) |
| 8 | 08xx | file names: case, 8.3 cutting, odd chars, paths with `.` `..` `/` `\\`, drive relative `X:name` |
| 9 | 09xx | handles: 2 handles on 1 file, Fclose twice, wrong handles, Fforce / Fdup (redirection) |
| P | 0Axx | Pexec of a generated program from the tested drive: mode 0 / 3, command line, current drive / path in the child |
| L | 0Bxx | limits: 60 folders, deep folders, 300 files, max open files - runs last |

## Autorun (no keys)

`CE_TESTS.INF` in the root of the drive `ce_tests` starts from runs the listed tests and quits - e.g. the app in
`AUTO\` of the CE drive:

```
fs C A
fs A A
```

(`fs <drive> <group keys>`, `A` = all). At the end it prints `CE_TESTS AUTORUN DONE`. This is what `ce_hatari` uses:
`tests/fs.matrix` + `./fs_report.py out/<dir>` (see ../../ce_hatari/README.md).

## Native TOS limits (TOS 1.0x and also 2.06)

- GEMDOS keeps folder descriptors and open files in its small 'OS pool'. When it runs out, TOS prints
  `*** OUT OF INTERNAL MEMORY: *** USE FOLDR100.PRG TO GET MORE.` and `*** SYSTEM HALTED ***` (seen in Hatari on TOS 1.04
  and 2.06 with ~100 open files, and with folders 24 levels deep; TOS 1.02 even halted after the test ended). So on
  native drives (A: / B:) the test goes only 8 folders deep and skips the max open files test (0b30); 05xx / 09xx open
  at most 20 files. 60 folders side by side were fine. On the CE drive TOS never sees the folders or files - no limit
  but CE's own 40 open files.
- DTAs must be on even addresses - TOS writes words into them (CE_DD doesn't care).
- TOS 1.02 (GEMDOS 0.13) differs from 1.04 in many places: no archive bit on new files, folders can't be renamed or
  moved, Fdatime get returns the date in D0, Fattrib sets any bits. TOS 1.04, 1.62 and 2.06 gave identical results.

## TOS quirks the CE drive copies on purpose

Intentional, to reproduce TOS behavior (old software might rely on it) - marked so in the tests and in the CE sources:

- `Fwrite()` through a handle opened for reading (`Fopen(name, 0)`) writes (0907) - the host opens mode 0 for writing
  too, if the file isn't read only.
- `Fcreate()` with wildcards creates the name with `?` on TOS 1.04 - 3.06 (`STAR*.TXT` -> `STAR????.TXT`, 080d / 080e),
  TOS 4 returns EBADRQ. On the host the `?` is U+FF1F (`?` can't be stored on Windows / FAT).
- Writing doesn't change the file date on TOS 1.04 - 3.06 - it keeps the one from Fopen / Fcreate / Fdatime (0723,
  0727). TOS 4 updates the date on write, so CE does too when CE_DD reports TOS 4.
- `Fdatime()` with an invalid date / time (e.g. 0xffff) - TOS keeps it as it is and gives it back (0726). The host
  time can't hold it, so CE keeps it in the extended attribute `user.atari.datetime` with the host mtime it belongs to
  (ignored once the file changes).
- `Frename()` to the file's own name is EACCDN (045d).
- `Fdelete()` with a wildcard deletes the first matching file on TOS 1.04 - 3.06 (0464), TOS 4 returns EBADRQ. 'First'
  is the first slot of the TOS folder - CE takes the oldest file (host creation time, then name), also for `Fopen()`.
- `Fdelete()` of an open file deletes it, but its `Fclose()` returns EINTRN on TOS 1.04 - 3.06 (090b), TOS 4 returns 0.
- `Frename()` of a folder into another folder is EACCDN on TOS 1.04 - 3.06 (045a) - a folder is renamed only in place.
  TOS 4 moves it.
- A `.NAME` created by the Atari is a normal file, not hidden (0807) - its attributes go to `user.atari.attribs`; files
  starting with `.` made on the host (no such xattr) are still hidden, Mac / Unix style.

TOS 4 stores `SP CE.TXT` with the space, but Fsfirst lists it as `SP.TXT` - and it can't be deleted by that name
(0806 deletes it by the full name). CE stores `SP.TXT` like TOS 1.04 - 3.06, not copied.

Names: `+ , ; = [ ]` stay as they are, Atari chars 0x80 - 0xb8 are stored as their UTF-8 equivalent, other high chars
as U+F700 + char - the Atari gets the same name back (080a - 080c). Host names which TOS couldn't create (lower case,
long) are still shortened / transliterated (`Café.txt` -> `CAFE.TXT`).

Fforce / Fdup of CE files (0910 - 0912) work in CE_DD, also for Cconws / Cconout / Cconin ... of a forced standard
handle. Two handles on one file see each other's writes at once (0901 / 0902).

Handles: CE files get Atari handles 80 - 119, 40 open files at most (all processes together). Native TOS 4.04 gives
19 per process, TOS 1.04 / 2.06 halt with 'OUT OF INTERNAL MEMORY' first - see above.
