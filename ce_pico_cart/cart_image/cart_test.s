| The cartridge of ce_pico_cart: the CE_DD boot loader (TODO.md step 5) + the tests of steps 1 - 3.
|
| Boot loader (bootInit, CA_INIT bit 27: after the GEMDOS init, before booting from disks) - does what the ACSI boot
| sector of the translated drive does (ce_dd_bootsectors), through the cartridge:
|   1. waits till the Pico is connected to the CE host (PROTO_CMD_BOOT_STATUS), shows its network state; ESC / Space or
|      60 s: give up, boot on without CE_DD. Shift held at boot: skip it all.
|   2. checks that the CE translated drive answers (TRAN_CMD_IDENTIFY on ID 0 - on the cartridge any ID means the CE
|      device, the host maps it)
|   3. reads sector 0 of it - the host's boot sector of CE_DD, its config ('XX', RAM size, ID, sector count)
|   4. Malloc(RAM size), reads sectors 1 - count (the level 2 boot sector + CE_DD.PRG from the host's config drive)
|   5. jumps to the level 2 boot sector with A1 = the RAM, A2 = A1 + 512 (as ce_dd.bs does) - it relocates CE_DD and
|      runs it, CE_DD returns here with rts, the boot goes on
| CE_DD then finds the device on the cartridge itself (libacsiscsi IF_CART).
|
| TOS 2.06 / 3.06 / 4.0x cold start: TOS runs this init BEFORE its memory test, which overwrites the RAM from _membot
| up with test patterns - CE_DD loaded here would be wiped while its VBL is hooked, the machine crashes (found in Hatari,
| see ce_hatari/). So when the test is still to come, the loader shows a message and doesn't load CE_DD - a warm reset
| then loads it (see tosMemTestPending). TT / Falcon have SCSI (and the Falcon IDE) anyway - the cartridge isn't their
| main way; it is also untested on real 030 machines (bus timing).
|
| The tests (CARTTEST.TOS on the desktop - the cartridge drive):
|
| Test cartridge part (TODO.md steps 1 + 2): the Pico serves this code at the start of ROM4 ($FA0000), a known
| pattern at ROM4 $2000 - $3BFF (ROM3 is only timed) - see ../cart_bus.cpp, cartBusFillTestImage() - and the
| protocol reply block + data from ROM4 $4000 - see ../cart_protocol.h.
|
| Built by make_cart_image.py into ../cart_test_image.h.
|
| - from the desktop (cartridge drive, CARTTEST.TOS): 16 bus test passes, a long protocol test, the CE test, a key
|
| A bus test pass:
|   1. word reads of ROM4 $2000 - $3BFF - compared with the pattern
|   2. byte reads of the odd addresses there (/UDS H, only /LDS L - what the command protocol uses), then the even ones
|   3. 64 kB of word reads of ROM3 - timed, not compared (ROM3 has no data of its own, it carries the commands)
|
| Pattern: the word at offset o of a window: idx = o / 2, value = idx ^ rol.w(idx, 7) ^ salt, salt ROM4 0xA55A, ROM3 0x5AA5.
| Keep it the same as cartPatternWord() in ../cart_bus.cpp.
|
| The protocol test (protoTest):
|   - ECHO frames of 8 - 39 words, each with its own payload (seed), the reply data compared word by word
|   - ECHO frames of 16 kB: the time of sending them (send speed, includes computing the payload)
|   - read speed: 16 x 16 kB of the reply window with move.l, without and with storing it to RAM (copy) - timed as one
|     block, a single 16 kB read takes ~7 ms, about one 5 ms tick
|   - one frame with a wrong checksum - the reply must say PROTO_ST_BAD_CHECKSUM
|   - INFO: the counters of the Pico
|
| The CE test (ceTest, TODO.md step 3) - PROTO_CMD_CE through the Pico to the CE host, with the host's TEST_READ /
| TEST_WRITE commands of the translated drive (they don't touch any disk):
|   - TEST_READ of 512 B on ID 0 (on the cartridge any ID means the CE device): prints what it answers - status 00 and
|     the right data = OK
|   - then TEST_READ of 32 kB (copied to RAM + checked) and TEST_WRITE of 32 kB (checked by the host), timed
|
| The code runs straight from the cartridge - position dependent only through the header (CART_BASE).

    .equ    CART_BASE,      0xfa0000
    .equ    ROM3_BASE,      0xfb0000
    .equ    PATTERN_START,  0x2000          | ROM4 offset where the pattern starts - the code must stay below it
    .equ    PATTERN_END,    0x3C00          | ...and ends - the IKBD emulation block of cart_protocol.h is after it
    .equ    SALT_ROM4,      0xa55a
    .equ    SALT_ROM3,      0x5aa5
    .equ    HZ200,          0x4ba
    .equ    SYSBASE,        0x4f2                   | -> OS header, +2: TOS version
    .equ    TOS4_BOOTDELAY, 0xa82                   | TOS 4.04 internal (byte): boot delay in s - see tosMemTestPending
    .equ    BOOTDELAY_MAX,  80                      | TOS 2.06 / 3.06: the fixed memory test window, TOS 4.04: the max
    .equ    MEMTEST_PAUSE,  5 * 200                 | how long the message stays (or a key)
    .equ    PASSES_BOOT,    2
    .equ    PASSES_APP,     16

    | protocol - keep in sync with ../cart_protocol.h
    .equ    PROTO_MAGIC1,   0xca7e
    .equ    PROTO_MAGIC2,   0x5ec7
    .equ    CMD_ECHO,       1
    .equ    CMD_INFO,       2
    .equ    CMD_STATS_CLEAR, 3
    .equ    CMD_BOOT_STATUS, 4
    .equ    CMD_CE,         0x10
    .equ    CMD_CE_CONTINUE, 0x11
    .equ    ST_MORE,        9
    .equ    BOOTST_CONNECTING, 7
    .equ    BOOTST_CONNECTED, 8
    .equ    BOOT_WAIT_TICKS, 60 * 200               | 60 s for the Pico to get connected to the host
    .equ    TRAN_CMD_IDENTIFY, 0
    .equ    ST_NOT_CONNECTED, 4
    .equ    ST_NO_DEVICE,   5
    .equ    REPLY_SCSI,     CART_BASE + 0x400e
    .equ    REPLY_OFFSET,   CART_BASE + 0x4010      | where the read data starts (double buffered halves)
    .equ    CE_TIMEOUT,     1000                    | 5 s in 5 ms ticks - more than the Pico's host timeout (3 s)
    .equ    TEST_READ,      0x90
    .equ    TEST_WRITE,     0x91
    .equ    HOSTMOD_TRANSLATED, 3
    .equ    CE_BYTES,       32768
    .equ    CE_ITER_BOOT,   4
    .equ    CE_ITER_APP,    16
    .equ    ST_BAD_CHECKSUM, 1
    .equ    REPLY_TOKEN,    CART_BASE + 0x4000
    .equ    REPLY_STATUS,   CART_BASE + 0x4004
    .equ    REPLY_LENGTH,   CART_BASE + 0x4006
    .equ    REPLY_DATA,     CART_BASE + 0x4200
    .equ    BIG_WORDS,      8192                    | 16 kB frames
    .equ    REPLY_TIMEOUT,  400                     | 2 s in 5 ms ticks
    .equ    SMALL_BOOT,     20
    .equ    BIG_BOOT,       4
    .equ    SMALL_APP,      500
    .equ    BIG_APP,        32

    .text

cartStart:
    .dc.l   0xabcdef42                              | CA_MAGIC
hdrBoot:                                            | the 1st header (at $FA0004): the boot loader
    .dc.l   CART_BASE + (hdrTest - cartStart)       | CA_NEXT
    .dc.l   0x48000000 + CART_BASE + (bootInit - cartStart) | CA_INIT: bit 27 (before disk boot) + bit 30 (TOS app)
    .dc.l   CART_BASE + (bootApp - cartStart)       | CA_RUN - from the desktop it only tells what it is
    .dc.w   0                                       | CA_TIME
    .dc.w   0x5b91                                  | CA_DATE - 2025-12-17, just something valid
    .dc.l   cartEnd - cartStart                     | CA_SIZE
    .ascii  "CE_BOOT.TOS"                           | CA_NAME
    .dc.b   0
    .even
hdrTest:                                            | the 2nd one: the tests, desktop only
    .dc.l   0                                       | CA_NEXT - no more
    .dc.l   0x40000000 + CART_BASE + (noInit - cartStart)   | CA_INIT: bit 30 (TOS app), no init
    .dc.l   CART_BASE + (appRun - cartStart)        | CA_RUN
    .dc.w   0
    .dc.w   0x5b91
    .dc.l   cartEnd - cartStart
    .ascii  "CARTTEST.TOS"
    .dc.b   0
    .even

noInit:
    rts

| ------------------------------------------------------------------------------------------------------------------------
| boot loader - supervisor mode, GEMDOS is up. See the top.
| a6: a PS stats frame (protoTest's layout - nextToken + sendFrameBuf use it), a5: 1 kB work buffer (16 B CE header +
| a sector), d7: ID of the translated drive
bootInit:
    movem.l d0-d7/a0-a6,-(sp)
    move.w  #-1,-(sp)                               | Kbshift(-1): a Shift held? skip
    move.w  #11,-(sp)
    trap    #13
    addq.l  #4,sp
    and.w   #3,d0
    beq.s   bootMemTest
    lea     msgBootSkip(pc),a0
    bsr     print
    bra     bootDone
bootMemTest:
    bsr     tosMemTestPending                       | TOS 2.06+ cold start? CE_DD would be wiped - don't load it
    beq.s   bootStart
    lea     msgBootMemTest(pc),a0
    bsr     print
    move.l  HZ200.w,d6
    add.l   #MEMTEST_PAUSE,d6
bootMemTestPause:                                   | let the user read it - the memory test output follows
    bsr     keyPressed
    bne.s   bootMemTestKey
    cmp.l   HZ200.w,d6
    bhi.s   bootMemTestPause
    bra     bootDone
bootMemTestKey:
    bsr     keyGet
    bra     bootDone
bootStart:
    lea     -PS_SIZE(sp),sp
    movea.l sp,a6
    movea.l a6,a0
    moveq   #PS_SIZE / 4 - 1,d0
bootClear:
    clr.l   (a0)+
    dbra    d0,bootClear
    move.w  HZ200 + 2.w,PS_COUNTER(a6)

    lea     msgBoot(pc),a0
    bsr     print

    move.l  #1024,-(sp)                             | work buffer
    move.w  #0x48,-(sp)                             | Malloc()
    trap    #1
    addq.l  #6,sp
    tst.l   d0
    beq     bootFailMem
    movea.l d0,a5

    bsr     bootWaitHost
    tst.l   d0
    bne     bootFailFree

    bsr     bootFindId
    tst.w   d7
    bmi     bootFailNoId

    | sector 0 - the boot sector with the config
    moveq   #0,d0
    moveq   #1,d1
    bsr     bootRead6
    tst.l   d0
    bne     bootFailRead
    lea     16(a5),a0                               | find 'XX'
    move.w  #510,d1
bootFindXX:
    cmp.b   #'X',(a0)
    bne.s   bootFindXXNext
    cmp.b   #'X',1(a0)
    beq.s   bootFoundXX
bootFindXXNext:
    addq.l  #1,a0
    dbra    d1,bootFindXX
    bra     bootFailConfig
bootFoundXX:
    move.b  2(a0),d6                                | d6: RAM for the driver (big endian long, maybe odd address)
    lsl.l   #8,d6
    move.b  3(a0),d6
    lsl.l   #8,d6
    move.b  4(a0),d6
    lsl.l   #8,d6
    move.b  5(a0),d6
    moveq   #0,d5
    move.b  7(a0),d5                                | d5: sectors to read
    beq     bootFailConfig

    move.l  d6,-(sp)
    move.w  #0x48,-(sp)                             | Malloc()
    trap    #1
    addq.l  #6,sp
    tst.l   d0
    beq     bootFailFree
    movea.l d0,a3                                   | a3: the driver RAM

    | sectors 1 - count: level 2 boot sector + CE_DD
    moveq   #1,d0
    move.w  d5,d1
    movea.l a3,a4
    bsr     bootRead6Into
    tst.l   d0
    bne     bootFailReadDriver

    move.l  a5,-(sp)                                | the work buffer isn't needed any more
    move.w  #0x49,-(sp)                             | Mfree()
    trap    #1
    addq.l  #6,sp

    lea     msgBootRun(pc),a0
    bsr     print
    movea.l a3,a1                                   | as ce_dd.bs: A1 = level 2 boot sector, A2 = A1 + 512 (driver)
    lea     512(a3),a2
    jsr     bootGo                                  | CE_DD returns with rts
    bra.s   bootEnd

bootGo:
    jmp     (a1)

bootFailReadDriver:
    move.l  a3,-(sp)
    move.w  #0x49,-(sp)                             | Mfree()
    trap    #1
    addq.l  #6,sp
bootFailRead:
    lea     msgBootFailRead(pc),a0
    bra.s   bootFailPrint
bootFailConfig:
    lea     msgBootFailConfig(pc),a0
    bra.s   bootFailPrint
bootFailNoId:
    lea     msgBootFailNoId(pc),a0
bootFailPrint:
    bsr     print
bootFailFree:
    move.l  a5,-(sp)
    move.w  #0x49,-(sp)                             | Mfree()
    trap    #1
    addq.l  #6,sp
    bra.s   bootEnd
bootFailMem:
    lea     msgNoMem(pc),a0
    bsr     print
bootEnd:
    lea     PS_SIZE(sp),sp                          | (a6 may be gone after CE_DD - sp isn't)
bootDone:
    movem.l (sp)+,d0-d7/a0-a6
    rts

| TOS 2.06 / 3.06 / 4.0x: is the cold start memory test still to come? -> Z clear (bne): yes, don't load CE_DD now.
| TOS calls the test right after this init (2.06 $E00898, 3.06 $E008C0, 4.04 $E00790) and runs it while
|   2.06, 3.06: _hz_200 < 80 * 200 (fixed)
|   4.04:       _hz_200 < boot delay * 200 (the boot delay: byte at $A82, in s, from the NVRAM, at most 80)
| It overwrites the RAM from _membot up. _hz_200 keeps counting over a warm reset, so after a warm reset (later than
| the window after power on) the test is skipped and CE_DD can load. TOS 1.0x, 1.62, 2.05, 3.01, 3.05 have no such test (2.05 /
| 3.01 / 3.05 only wait for the hard disk; 1.62 neither). 2.02 not checked - taken as without the test.
| In Hatari the TT (3.06) only passed by luck: its slow emulated boot reached the test after 85 s.
| $A82 is internal to TOS 4.04 - other / patched TOS 4 versions (CT60, memory extensions) may differ: a value that
| doesn't look like a boot delay means the maximum (80 s), so the check rather says 'reset needed' than lets it crash.
| Not 100 %: a patched TOS without the test also gets the message on a cold start - a warm reset helps.
tosMemTestPending:
    movem.l d0/a0,-(sp)
    movea.l SYSBASE.w,a0
    move.w  2(a0),d0                                | TOS version
    cmp.w   #0x0206,d0
    beq.s   tmtMax                                  | 2.06: fixed 80 s
    cmp.w   #0x0306,d0
    bcs.s   tmtNo                                   | < 3.06 (but 2.06): no test after the cartridge init
    cmp.w   #0x0400,d0
    bcs.s   tmtMax                                  | 3.06+: fixed 80 s
    moveq   #0,d0                                   | 4.x: the boot delay
    move.b  TOS4_BOOTDELAY.w,d0
    beq.s   tmtMax
    cmp.w   #BOOTDELAY_MAX,d0
    bls.s   tmtDelay
tmtMax:
    moveq   #BOOTDELAY_MAX,d0
tmtDelay:
    mulu.w  #200,d0                                 | in 200 Hz ticks
    cmp.l   HZ200.w,d0
    bls.s   tmtNo                                   | the delay is over - no test
    moveq   #1,d0                                   | ne: the test is to come
    bra.s   tmtEnd
tmtNo:
    moveq   #0,d0                                   | eq
tmtEnd:
    movem.l (sp)+,d0/a0                             | movem doesn't change the flags
    rts

| Waits till the Pico is connected to the host, shows its state when it changes -> d0.l: 0 connected, -1 gave up
bootWaitHost:
    movem.l d1-d7/a0-a2,-(sp)
    move.l  HZ200.w,d6
    add.l   #BOOT_WAIT_TICKS,d6                     | d6: give up then
    moveq   #-1,d5                                  | d5: the state shown now
bootWaitLoop:
    bsr     nextToken
    moveq   #CMD_BOOT_STATUS,d0
    moveq   #0,d2
    movea.l a5,a0
    bsr     sendFrameBuf
    bsr     waitReply
    moveq   #0,d4                                   | no reply: state 0
    tst.l   d0
    bne.s   bootWaitState
    move.w  REPLY_DATA,d4
    cmp.w   #BOOTST_CONNECTED,d4
    beq     bootWaitConnected
bootWaitState:
    cmp.w   d4,d5
    beq.s   bootWaitKey
    move.w  d4,d5
    lea     msgCr(pc),a0                            | the new state over the old one
    bsr     print
    cmp.w   #BOOTST_CONNECTED,d4
    bhi.s   bootWaitUnknown
    move.w  d4,d0
    add.w   d0,d0
    lea     bootStateTexts(pc),a0
    adda.w  0(a0,d0.w),a0                           | table of offsets from bootStateTexts
    bsr     print
    cmp.w   #BOOTST_CONNECTING,d4
    bne.s   bootWaitEol
    movea.l #REPLY_DATA + 6,a1                      | the host IP
    bsr     printIp
    bra.s   bootWaitEol
bootWaitUnknown:
    moveq   #0,d0
    move.w  d4,d0
    bsr     printDec
bootWaitEol:
    lea     msgEol(pc),a0
    bsr     print
bootWaitKey:
    bsr     keyPressed
    beq.s   bootWaitTime
    bsr     keyGet
    cmp.b   #27,d0                                  | ESC
    beq.s   bootWaitGiveUp
    cmp.b   #' ',d0
    beq.s   bootWaitGiveUp
bootWaitTime:
    cmp.l   HZ200.w,d6
    bls.s   bootWaitGiveUp
    move.l  HZ200.w,d0                              | 250 ms
    add.l   #50,d0
bootWaitPause:
    cmp.l   HZ200.w,d0
    bhi.s   bootWaitPause
    bra     bootWaitLoop
bootWaitGiveUp:
    lea     msgBootGaveUp(pc),a0
    bsr     print
    moveq   #-1,d0
    bra.s   bootWaitEnd
bootWaitConnected:
    lea     msgCr(pc),a0
    bsr     print
    lea     msgBootConnected(pc),a0
    bsr     print
    moveq   #0,d0
bootWaitEnd:
    movem.l (sp)+,d1-d7/a0-a2
    rts

| a1: 4 bytes of an IP -> printed a.b.c.d
printIp:
    movem.l d0-d1/a0-a1,-(sp)
    moveq   #3,d1
printIpLoop:
    moveq   #0,d0
    move.b  (a1)+,d0
    bsr     printDec
    tst.w   d1
    beq.s   printIpNext
    moveq   #'.',d0
    bsr     putChar
printIpNext:
    dbra    d1,printIpLoop
    movem.l (sp)+,d0-d1/a0-a1
    rts

| -> d7.w: 0 when the translated drive answers TRAN_CMD_IDENTIFY with 'CosmosEx translated disk', -1 not. Only ID 0 -
| on the cartridge any ID means the CE device (the host maps it, HDD_IF_CART).
bootFindId:
    movem.l d0-d6/a0-a4,-(sp)
    moveq   #0,d7
    move.w  #6,(a5)                                 | CDB: ID, 'C', 'E', HOSTMOD_TRANSLATED, TRAN_CMD_IDENTIFY, 0
    move.b  d7,d0
    lsl.b   #5,d0
    move.b  d0,2(a5)
    move.b  #'C',3(a5)
    move.b  #'E',4(a5)
    move.b  #HOSTMOD_TRANSLATED,5(a5)
    move.b  #TRAN_CMD_IDENTIFY,6(a5)
    clr.b   7(a5)
    clr.l   8(a5)
    clr.l   12(a5)
    lea     16(a5),a4
    move.l  #512,d4
    bsr     bootCeRead
    tst.l   d0
    bne.s   bootFindIdNext
    lea     16(a5),a0                               | the identity string?
    lea     msgIdentity(pc),a1
    moveq   #24 - 1,d1
bootFindIdCmp:
    cmp.b   (a0)+,(a1)+
    bne.s   bootFindIdNext
    dbra    d1,bootFindIdCmp
    bra.s   bootFindIdDone                          | found
bootFindIdNext:
    moveq   #-1,d7
bootFindIdDone:
    movem.l (sp)+,d0-d6/a0-a4
    rts

| READ(6) of 1 sector into the work buffer (a5 + 16) - d0.l: sector -> d0.l: 0 ok
bootRead6:
    move.l  a4,-(sp)
    lea     16(a5),a4
    bsr     bootRead6Into
    movea.l (sp)+,a4
    rts

| READ(6) from the translated drive (d7) - d0.l: sector, d1.w: count, a4: where -> d0.l: 0 ok
bootRead6Into:
    movem.l d1-d7/a0-a4,-(sp)
    move.w  #6,(a5)                                 | CDB: ID + READ(6), LBA (21 bit), count, 0
    move.b  d7,d2
    lsl.b   #5,d2
    or.b    #0x08,d2
    move.b  d2,2(a5)
    swap    d0
    and.b   #0x1f,d0
    move.b  d0,3(a5)
    swap    d0
    move.b  d0,5(a5)
    lsr.w   #8,d0
    move.b  d0,4(a5)
    move.b  d1,6(a5)
    clr.b   7(a5)
    clr.l   8(a5)
    clr.l   12(a5)
    moveq   #0,d4
    move.w  d1,d4
    moveq   #9,d0
    lsl.l   d0,d4                                   | d4: bytes
    bsr     bootCeRead
    movem.l (sp)+,d1-d7/a0-a4
    rts

| A CE read command (CDB in the CE header at a5) - the data into a4, at most d4.l bytes; MORE parts are copied and
| continued. -> d0.l: 0 = all good (status OK, SCSI status 0), else -1 (no reply) or protocol status << 8 | SCSI status
bootCeRead:
    movem.l d1-d7/a0-a4,-(sp)
    bsr     nextToken
    move.w  #CMD_CE,d0
    moveq   #8,d2
    movea.l a5,a0
    bsr     sendFrameBuf
bootCeReadWait:
    move.l  #CE_TIMEOUT,d0
    bsr     waitReplyTicks
    tst.l   d0
    bne.s   bootCeReadEnd                               | -1
    move.w  REPLY_STATUS,d3
    cmp.w   #ST_MORE,d3
    beq.s   bootCeReadMore
    tst.w   d3
    bne.s   bootCeReadResult
    bsr     bootCeCopy                              | OK - the last part
bootCeReadResult:
    moveq   #0,d0
    move.w  d3,d0
    lsl.w   #8,d0
    move.b  REPLY_SCSI + 1,d0
    bra.s   bootCeReadEnd
bootCeReadMore:
    bsr     bootCeCopy
    bsr     nextToken
    move.w  #CMD_CE_CONTINUE,d0
    moveq   #0,d2
    bsr     sendFrameBuf
    bra.s   bootCeReadWait
bootCeReadEnd:
    movem.l (sp)+,d1-d7/a0-a4
    rts

| copies min(reply length, d4) bytes of the reply data to a4 (even) - a4, d4 move on
bootCeCopy:
    moveq   #0,d0
    move.w  REPLY_LENGTH,d0
    cmp.l   d4,d0
    bls.s   bootCeCopyGo
    move.l  d4,d0
bootCeCopyGo:
    sub.l   d0,d4
    movea.l #REPLY_DATA,a0
    moveq   #0,d1
    move.w  REPLY_OFFSET,d1                         | the half the data is in
    adda.l  d1,a0
    move.l  d0,d1
    lsr.l   #2,d1
    beq.s   bootCeCopyTail
    subq.w  #1,d1
bootCeCopyLong:
    move.l  (a0)+,(a4)+
    dbra    d1,bootCeCopyLong
bootCeCopyTail:
    and.w   #3,d0
    beq.s   bootCeCopyDone
    subq.w  #1,d0
bootCeCopyByte:
    move.b  (a0)+,(a4)+
    dbra    d0,bootCeCopyByte
bootCeCopyDone:
    rts

| desktop: CE_BOOT.TOS only tells what it is
bootApp:
    pea     msgBootApp(pc)
    move.w  #9,-(sp)                                | Cconws()
    trap    #1
    addq.l  #6,sp
    move.w  #1,-(sp)                                | Cconin()
    trap    #1
    addq.l  #2,sp
    clr.w   -(sp)                                   | Pterm0()
    trap    #1

bootStateTexts:                                     | offsets of the texts of the states 0 - 8
    .dc.w   bst0 - bootStateTexts
    .dc.w   bst1 - bootStateTexts
    .dc.w   bst2 - bootStateTexts
    .dc.w   bst3 - bootStateTexts
    .dc.w   bst4 - bootStateTexts
    .dc.w   bst5 - bootStateTexts
    .dc.w   bst6 - bootStateTexts
    .dc.w   bst7 - bootStateTexts
    .dc.w   bst8 - bootStateTexts
bst0:   .asciz  "no answer from the cartridge"
bst1:   .asciz  "starting"
bst2:   .asciz  "no ethernet chip!"
bst3:   .asciz  "no network cable"
bst4:   .asciz  "waiting for IP address"
bst5:   .asciz  "no answer from DHCP, retrying"
bst6:   .asciz  "looking for the CE host"
bst7:   .asciz  "connecting to the CE host "
bst8:   .asciz  "connected"
msgBoot:            .asciz  "\r\nCosmosEx cartridge - ESC: skip\r\n"
msgBootSkip:        .asciz  "\r\nCosmosEx cartridge - skipped (Shift)\r\n"
msgBootMemTest:     .asciz  "\r\nCosmosEx cartridge: TOS cold start - its memory\r\ntest would overwrite CE_DD, so it is not loaded.\r\nPress RESET (warm start) to load CE_DD.\r\n"
msgBootConnected:   .asciz  "connected to the CE host\033K\r\n"
msgBootGaveUp:      .asciz  "\r\nCosmosEx: not loaded\r\n"
msgBootRun:         .asciz  "CosmosEx: running CE_DD from the host\r\n"
msgBootFailNoId:    .asciz  "CosmosEx: no translated drive on the host\r\n"
msgBootFailRead:    .asciz  "CosmosEx: reading CE_DD failed\r\n"
msgBootFailConfig:  .asciz  "CosmosEx: bad boot sector from the host\r\n"
msgBootApp:         .asciz  "CosmosEx cartridge boot loader - it runs at boot,\r\nloads CE_DD from the host. Hold Shift to skip it.\r\n"
msgIdentity:        .ascii  "CosmosEx translated disk"
msgCr:              .asciz  "\r"
msgEol:             .asciz  "\033K"
    .even

| ------------------------------------------------------------------------------------------------------------------------
| desktop application - user mode, so the test runs through Supexec(). TOS gives a started program all the free memory -
| give it back (keep the basepage + 8 kB for the stack), the tests Malloc() their buffers.
appRun:
    movea.l 4(sp),a5                                | basepage
    move.l  #0x100 + 0x2000,d0
    lea     0(a5,d0.l),sp                           | the stack at the end of the kept block
    move.l  d0,-(sp)
    move.l  a5,-(sp)
    clr.w   -(sp)
    move.w  #0x4a,-(sp)                             | Mshrink()
    trap    #1
    lea     12(sp),sp

    pea     appSuper(pc)
    move.w  #38,-(sp)                               | Supexec()
    trap    #14
    addq.l  #6,sp
    lea     msgPressKey(pc),a0
    bsr     print
    bsr     keyGet
    clr.w   -(sp)                                   | Pterm0()
    trap    #1

| FLOCK set for the whole test: CE_DD (when installed) talks to the cartridge from its VBL code when FLOCK is free - its
| frames would get mixed into ours
appSuper:
    move.w  0x43e.w,-(sp)                           | FLOCK
    move.w  #-1,0x43e.w
    lea     msgBanner(pc),a0
    bsr     print
    moveq   #PASSES_APP,d0
    bsr     testPasses
    move.w  #SMALL_APP,d0
    move.w  #BIG_APP,d1
    move.w  #CE_ITER_APP,d2
    bsr     protoTest
    move.w  (sp)+,0x43e.w
    rts

| ------------------------------------------------------------------------------------------------------------------------
| d0.w: count of passes. Supervisor mode. Prints the result of each pass.
testPasses:
    movem.l d0-d7/a0-a6,-(sp)
    lea     -8(sp),sp                               | the 1st error - the code is in ROM, variables on the stack
    movea.l sp,a6                                   | a6: 0..3 address, 4..5 read, 6..7 expected
    move.w  d0,d7
    subq.w  #1,d7
    moveq   #0,d6                                   | d6: pass number
passLoop:
    addq.w  #1,d6
    lea     msgPass(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  d6,d0
    bsr     printDec
    lea     msgColon(pc),a0
    bsr     print

    moveq   #0,d5                                   | d5: errors in this pass
    clr.l   (a6)                                    | address of the 1st error - 0: none

    | ROM4 words from PATTERN_START
    movea.l #CART_BASE + PATTERN_START,a0
    move.l  #(PATTERN_END - PATTERN_START) / 2,d4   | below the IKBD block
    move.w  #PATTERN_START / 2,d3                   | 1st idx
    move.w  #SALT_ROM4,d2
    bsr     checkWords

    | ROM4 bytes of the pattern, odd (/UDS H) and even addresses
    movea.l #CART_BASE + PATTERN_START + 1,a0
    bsr     checkBytes
    movea.l #CART_BASE + PATTERN_START,a0
    bsr     checkBytes

    | ROM3 words - only timed: ROM3 has no data of its own (it carries the commands), its content isn't checked
    move.l  HZ200.w,-(sp)
    movea.l #ROM3_BASE,a0
    move.w  #0x10000 / 8 - 1,d4
rom3Read:
    tst.w   (a0)+
    tst.w   (a0)+
    tst.w   (a0)+
    tst.w   (a0)+
    dbra    d4,rom3Read
    move.l  HZ200.w,d4
    sub.l   (sp)+,d4                                | d4: ticks of 64 kB word reads (5 ms each)

    tst.l   d5
    bne.s   passErrors
    lea     msgOk(pc),a0
    bsr     print
    bra.s   passSpeed
passErrors:
    move.l  d5,d0
    bsr     printDec
    lea     msgErrors(pc),a0
    bsr     print
    move.l  (a6),d0
    bsr     printHex
    lea     msgRead(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  4(a6),d0
    bsr     printHex
    lea     msgExpected(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  6(a6),d0
    bsr     printHex

passSpeed:
    lea     msgSpeed(pc),a0                         | 64 kB in d4 ticks: kB/s = 64 * 200 / ticks
    bsr     print
    tst.l   d4
    bne.s   passSpeedDiv
    moveq   #1,d4
passSpeedDiv:
    move.l  #64 * 200,d0
    divu    d4,d0
    and.l   #0xffff,d0
    bsr     printDec
    lea     msgKbs(pc),a0
    bsr     print

    dbra    d7,passLoop
    lea     8(sp),sp
    movem.l (sp)+,d0-d7/a0-a6
    rts

| a0: address, d4.l: count of words, d3.w: idx of the 1st word, d2.w: salt. Counts errors in d5.
checkWords:
    move.w  d3,d0
    move.w  d0,d1
    rol.w   #7,d1
    eor.w   d1,d0
    eor.w   d2,d0                                   | d0: expected
    move.w  (a0)+,d1                                | d1: read
    cmp.w   d1,d0
    beq.s   checkWordsNext
    lea     -2(a0),a1
    bsr     storeErr
checkWordsNext:
    addq.w  #1,d3
    subq.l  #1,d4
    bne.s   checkWords
    rts

| a0: ROM3 address of the 1st byte (odd: low bytes, even: high bytes), checks every 2nd byte of ROM3. Counts errors in d5.
| a0: ROM4 address of the 1st pattern byte (odd: low bytes, even: high bytes), checks every 2nd byte of the pattern
| ($2000 - $3BFF). Counts errors in d5.
checkBytes:
    movem.l d2-d4,-(sp)
    move.l  #(PATTERN_END - PATTERN_START) / 2,d4
    move.w  #PATTERN_START / 2,d3                   | idx
checkBytesLoop:
    move.w  d3,d0
    move.w  d0,d1
    rol.w   #7,d1
    eor.w   d1,d0
    eor.w   #SALT_ROM4,d0                           | d0: expected word
    move.l  a0,d2
    btst    #0,d2
    bne.s   checkBytesLow
    lsr.w   #8,d0                                   | even address - the high byte
checkBytesLow:
    move.b  (a0),d1
    cmp.b   d1,d0
    beq.s   checkBytesNext
    and.w   #0xff,d0
    and.w   #0xff,d1
    movea.l a0,a1
    bsr     storeErr
checkBytesNext:
    addq.l  #2,a0
    addq.w  #1,d3
    subq.l  #1,d4
    bne.s   checkBytesLoop
    movem.l (sp)+,d2-d4
    rts

| a1: address, d1.w: read, d0.w: expected - counts the error in d5, keeps the 1st one at (a6)
storeErr:
    addq.l  #1,d5
    tst.l   (a6)
    bne.s   storeErrDone
    move.l  a1,(a6)
    move.w  d1,4(a6)
    move.w  d0,6(a6)
storeErrDone:
    rts

| ------------------------------------------------------------------------------------------------------------------------
| protocol test - d0.w: count of small ECHO frames, d1.w: count of 16 kB ECHO frames. Supervisor mode.
|
| stats on the stack, a6:
    .equ    PS_OK,          0       | long: ECHO frames with the right reply
    .equ    PS_TIMEOUT,     4       | long: no reply in 2 s
    .equ    PS_BADDATA,     8       | long: reply data differs
    .equ    PS_BADSTATUS,   12      | long: wrong status or length
    .equ    PS_SENDTICKS,   16      | long: 5 ms ticks of sending the big frames
    .equ    PS_READTICKS,   20      | long: unused
    .equ    PS_COUNTER,     24      | word: token counter
    .equ    PS_SMALL,       26      | word
    .equ    PS_BIG,         28      | word
    .equ    PS_SENT,        32      | long: words sent (all frames after STATS_CLEAR, incl. INFO) - compare with the Pico's
    .equ    PS_ERR,         36      | word: the 1st failure is recorded (not 0)
    .equ    PS_ERR_N,       38      | word: its payload words
    .equ    PS_ERR_IDX,     40      | word: index of the 1st wrong word, $FFFF: bad status / length
    .equ    PS_ERR_WANT,    42      | word: expected word / length
    .equ    PS_ERR_GOT,     44      | word: read word / length
    .equ    PS_ERR_STATUS,  46      | word: status of the reply
    .equ    PS_CE_ITER,     48      | word: TEST_READ / TEST_WRITE count of the CE test
    .equ    PS_SIZE,        52

protoTest:
    movem.l d0-d7/a0-a6,-(sp)
    lea     -PS_SIZE(sp),sp
    movea.l sp,a6
    movea.l a6,a0
    moveq   #PS_SIZE / 4 - 1,d4                     | not d0 - d2: the arguments
protoClear:
    clr.l   (a0)+
    dbra    d4,protoClear
    move.w  HZ200 + 2.w,PS_COUNTER(a6)             | tokens differ from the ones before a reset
    move.w  d0,PS_SMALL(a6)
    move.w  d1,PS_BIG(a6)
    move.w  d2,PS_CE_ITER(a6)

    lea     msgProto(pc),a0
    bsr     print

    | zero the counters of the Pico - the words of this frame aren't in them
    bsr     nextToken
    moveq   #CMD_STATS_CLEAR,d0
    moveq   #0,d2
    moveq   #0,d3
    moveq   #0,d4
    bsr     sendFrame
    bsr     waitReply
    clr.l   PS_SENT(a6)

    | small ECHO frames: n = 8 + (k & 31) words, seed k
    move.w  PS_SMALL(a6),d7
    beq.s   protoSmallDone
    subq.w  #1,d7
    moveq   #0,d6
protoSmall:
    addq.w  #1,d6
    move.w  d6,d2
    and.w   #31,d2
    addq.w  #8,d2
    move.w  d6,d3
    bsr     oneEcho
    dbra    d7,protoSmall
protoSmallDone:

    | big ECHO frames, timed
    move.w  PS_BIG(a6),d7
    beq     protoBigDone
    subq.w  #1,d7
protoBig:
    bsr     nextToken                               | d1: token
    moveq   #CMD_ECHO,d0
    move.w  #BIG_WORDS,d2
    move.w  d7,d3                                   | seed
    moveq   #0,d4
    move.l  HZ200.w,d5
    bsr     sendFrame
    sub.l   HZ200.w,d5
    sub.l   d5,PS_SENDTICKS(a6)                     | += end - start
    bsr     waitReply
    tst.l   d0
    bne.s   protoBigTimeout
    tst.w   REPLY_STATUS
    bne.s   protoBigBadStatus
    cmp.w   #BIG_WORDS * 2,REPLY_LENGTH
    bne.s   protoBigBadStatus
    bsr     checkEcho
    tst.l   d0
    bne.s   protoBigBadData
    addq.l  #1,PS_OK(a6)
    bra.s   protoBigNext
protoBigTimeout:
    addq.l  #1,PS_TIMEOUT(a6)
    bra.s   protoBigNext
protoBigBadStatus:
    addq.l  #1,PS_BADSTATUS(a6)
    bsr     recordBadStatus
    bra.s   protoBigNext
protoBigBadData:
    addq.l  #1,PS_BADDATA(a6)
protoBigNext:
    dbra    d7,protoBig
protoBigDone:

    | results of the ECHO frames
    move.l  PS_OK(a6),d0
    bsr     printDec
    lea     msgProtoOk(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  PS_SMALL(a6),d0
    add.w   PS_BIG(a6),d0
    bsr     printDec
    lea     msgProtoTimeouts(pc),a0
    bsr     print
    move.l  PS_TIMEOUT(a6),d0
    bsr     printDec
    lea     msgProtoBadData(pc),a0
    bsr     print
    move.l  PS_BADDATA(a6),d0
    bsr     printDec
    lea     msgProtoBadStatus(pc),a0
    bsr     print
    move.l  PS_BADSTATUS(a6),d0
    bsr     printDec
    lea     msgCrLf(pc),a0
    bsr     print

    tst.w   PS_ERR(a6)
    beq.s   protoNoErr
    lea     msgErr1(pc),a0                          | 1st failure: n, idx, want, got, status
    bsr     print
    moveq   #0,d0
    move.w  PS_ERR_N(a6),d0
    bsr     printDec
    lea     msgErr2(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  PS_ERR_IDX(a6),d0
    bsr     printHex4
    lea     msgErr3(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  PS_ERR_WANT(a6),d0
    bsr     printHex4
    lea     msgErr4(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  PS_ERR_GOT(a6),d0
    bsr     printHex4
    lea     msgErr5(pc),a0
    bsr     print
    moveq   #0,d0
    move.w  PS_ERR_STATUS(a6),d0
    bsr     printDec
    lea     msgCrLf(pc),a0
    bsr     print
protoNoErr:

    | speeds: kB/s = big frames * 16 * 200 / ticks
    move.w  PS_BIG(a6),d0
    beq.s   protoNoSpeed
    lea     msgSend(pc),a0
    bsr     print
    move.l  PS_SENDTICKS(a6),d1
    bsr     printSpeed
    lea     msgKbs(pc),a0
    bsr     print
protoNoSpeed:
    bsr     readSpeedTest

    | a frame with a wrong checksum
    lea     msgBadChk(pc),a0
    bsr     print
    bsr     nextToken
    moveq   #CMD_ECHO,d0
    moveq   #4,d2
    moveq   #1,d3
    moveq   #1,d4                                   | corrupt the checksum
    bsr     sendFrame
    bsr     waitReply
    lea     msgTimeout(pc),a0
    tst.l   d0
    bne.s   protoBadChkPrint
    lea     msgOkCrLf(pc),a0
    cmp.w   #ST_BAD_CHECKSUM,REPLY_STATUS
    beq.s   protoBadChkPrint
    lea     msgFailed(pc),a0
protoBadChkPrint:
    bsr     print

    | INFO - the counters of the Pico
    bsr     nextToken
    moveq   #CMD_INFO,d0
    moveq   #0,d2
    moveq   #0,d3
    moveq   #0,d4
    bsr     sendFrame
    bsr     waitReply
    tst.l   d0
    bne.s   protoInfoTimeout
    lea     msgSent(pc),a0                          | words sent by us - the Pico's "ROM3 w" must be the same
    bsr     print
    move.l  PS_SENT(a6),d0
    bsr     printDec
    lea     msgCrLf(pc),a0
    bsr     print
    lea     msgInfo(pc),a0                          | ok, bad checksum, too long, dropped, ring nearly full, ROM3 words, odd, late
    bsr     print
    movea.l #REPLY_DATA,a1
    lea     msgInfoNames(pc),a2
    moveq   #7,d7
protoInfoLoop:
    movea.l a2,a0
    bsr     print
protoInfoSkip:
    tst.b   (a2)+                                   | to the next name
    bne.s   protoInfoSkip
    move.l  (a1)+,d0
    bsr     printDec
    dbra    d7,protoInfoLoop
    lea     msgCrLf(pc),a0
    bsr     print
    bra.s   protoEnd
protoInfoTimeout:
    lea     msgInfo(pc),a0
    bsr     print
    lea     msgTimeout(pc),a0
    bsr     print

protoEnd:
    bsr     ceTest
    lea     PS_SIZE(sp),sp
    movem.l (sp)+,d0-d7/a0-a6
    rts

| d0.w: count of big frames, d1.l: ticks - prints big frames * 16 kB * 200 / ticks
printSpeed:
    movem.l d0-d1,-(sp)
    tst.l   d1
    bne.s   printSpeedDiv
    moveq   #1,d1
printSpeedDiv:
    mulu    #16 * 200,d0
    divu    d1,d0
    and.l   #0xffff,d0
    bsr     printDec
    movem.l (sp)+,d0-d1
    rts

| ------------------------------------------------------------------------------------------------------------------------
| CE test - see the top. Runs inside protoTest (a6: its stats - token counter, sent words).
ceTest:
    movem.l d0-d7/a0-a5,-(sp)
    lea     msgCe(pc),a0
    bsr     print

    move.l  #16 + CE_BYTES,-(sp)                    | buffer: 16 B CE header + data
    move.w  #0x48,-(sp)                             | Malloc()
    trap    #1
    addq.l  #6,sp
    tst.l   d0
    bne.s   ceTestMem
    lea     msgNoMem(pc),a0
    bsr     print
    lea     msgCrLf(pc),a0
    bsr     print
    bra     ceTestEnd
ceTestMem:
    movea.l d0,a2                                   | a2: buffer
    moveq   #-1,d7                                  | d7: ID of the translated drive, -1 not found yet

    | TEST_READ 512 B, xor $1234 - just ID 0, the cartridge is one device
    moveq   #0,d6
ceScan:
    move.w  d6,d0
    move.w  #TEST_READ,d1
    move.l  #512,d2
    move.w  #0x1234,d3
    bsr     ceCommand
    tst.l   d0
    bpl.s   ceScanReply
    lea     msgTo(pc),a0                            | no reply
    bsr     print
    bra.s   ceScanNext
ceScanReply:
    move.w  d0,d4
    lsr.w   #8,d4                                   | d4: protocol status
    beq.s   ceScanScsi
    lea     msgNc(pc),a0
    cmp.w   #ST_NOT_CONNECTED,d4
    beq.s   ceScanPrint
    lea     msgDash(pc),a0
    cmp.w   #ST_NO_DEVICE,d4
    beq.s   ceScanPrint
    moveq   #'p',d0
    bsr     putChar
    move.w  d4,d0
    add.w   #'0',d0
    bsr     putChar
    bra.s   ceScanNext
ceScanScsi:
    and.w   #0xff,d0                                | SCSI status
    bne.s   ceScanHex
    move.l  #512,d2                                 | 00 - is the data right?
    move.w  #0x1234,d3
    lea     16(a2),a3
    bsr     ceCheckPattern
    bne.s   ceScanBadData
    lea     msgCeId(pc),a0
    tst.w   d7
    bpl.s   ceScanPrint
    move.w  d6,d7                                   | the 1st one
    bra.s   ceScanPrint
ceScanBadData:
    lea     msgBd(pc),a0
    bra.s   ceScanPrint
ceScanHex:
    bsr     printHex2
    bra.s   ceScanNext
ceScanPrint:
    bsr     print
ceScanNext:
    lea     msgCrLf(pc),a0
    bsr     print

    tst.w   d7
    bmi     ceTestFree

    | TEST_READ of 32 kB, copied to RAM, timed
    lea     msgCeRead(pc),a0
    bsr     print
    moveq   #0,d5                                   | d5: errors
    move.l  HZ200.w,d4
    move.w  PS_CE_ITER(a6),d6
    subq.w  #1,d6
ceRead:
    moveq   #'.',d0
    bsr     putChar
    move.w  d7,d0
    move.w  #TEST_READ,d1
    move.l  #CE_BYTES,d2
    move.w  #0x5a5a,d3
    bsr     ceCommand
    tst.l   d0
    beq.s   ceReadOk
    addq.l  #1,d5
    bsr     printCeCode
    bra.s   ceReadNext
ceReadOk:                                           | the data is in a2 + 16 already (copied by bootCeRead)
ceReadNext:
    dbra    d6,ceRead
    sub.l   HZ200.w,d4
    neg.l   d4
    lea     16(a2),a3                               | the last one copied - check it
    move.l  #CE_BYTES,d2
    move.w  #0x5a5a,d3
    bsr     ceCheckPattern
    beq.s   ceReadChecked
    addq.l  #1,d5
ceReadChecked:
    bsr     ceSpeedAndErrors

    | TEST_WRITE of 32 kB, the host checks the data, timed
    lea     msgCeWrite(pc),a0
    bsr     print
    lea     16(a2),a3                               | the data: counter ^ $C0DE
    move.w  #CE_BYTES / 2 - 1,d1
    moveq   #0,d0
ceWriteFill:
    move.w  d0,d2
    eor.w   #0xc0de,d2
    move.w  d2,(a3)+
    addq.w  #1,d0
    dbra    d1,ceWriteFill
    moveq   #0,d5
    move.l  HZ200.w,d4
    move.w  PS_CE_ITER(a6),d6
    subq.w  #1,d6
ceWrite:
    moveq   #'.',d0
    bsr     putChar
    move.w  d7,d0
    move.w  #TEST_WRITE,d1
    move.l  #CE_BYTES,d2
    move.w  #0xc0de,d3
    bsr     ceCommand
    tst.l   d0
    beq.s   ceWriteNext
    addq.l  #1,d5
    bsr     printCeCode
ceWriteNext:
    dbra    d6,ceWrite
    sub.l   HZ200.w,d4
    neg.l   d4
    bsr     ceSpeedAndErrors

ceTestFree:
    move.l  a2,-(sp)
    move.w  #0x49,-(sp)                             | Mfree()
    trap    #1
    addq.l  #6,sp
ceTestEnd:
    movem.l (sp)+,d0-d7/a0-a5
    rts

| d0.l: result of ceCommand -> prints "[to]" or "[PPSS]"
printCeCode:
    movem.l d0/a0,-(sp)
    moveq   #'[',d0
    bsr     putChar
    move.l  (sp),d0
    bpl.s   printCeCodeHex
    lea     msgTo(pc),a0
    bsr     print
    bra.s   printCeCodeEnd
printCeCodeHex:
    bsr     printHex4
printCeCodeEnd:
    moveq   #']',d0
    bsr     putChar
    movem.l (sp)+,d0/a0
    rts

| d4.l: ticks, d5.l: errors, PS_CE_ITER(a6) x 32 kB -> prints " N kB/s, errors E"
ceSpeedAndErrors:
    movem.l d0-d1,-(sp)
    moveq   #' ',d0
    bsr     putChar
    moveq   #0,d0
    move.w  PS_CE_ITER(a6),d0
    mulu    #32 * 200,d0
    move.l  d4,d1
    bne.s   ceSpeedDiv
    moveq   #1,d1
ceSpeedDiv:
    divu    d1,d0
    and.l   #0xffff,d0
    bsr     printDec
    lea     msgCeErrors(pc),a0
    bsr     print
    move.l  d5,d0
    bsr     printDec
    lea     msgCrLf(pc),a0
    bsr     print
    movem.l (sp)+,d0-d1
    rts

| a3: data, d2.l: bytes (even), d3.w: xor -> Z set when all the words are counter ^ xor
ceCheckPattern:
    movem.l d0-d2/a3,-(sp)
    lsr.l   #1,d2
    subq.w  #1,d2
    moveq   #0,d0
ceCheckLoop:
    move.w  d0,d1
    eor.w   d3,d1
    cmp.w   (a3)+,d1
    bne.s   ceCheckDone
    addq.w  #1,d0
    dbra    d2,ceCheckLoop
    moveq   #0,d0                                   | Z set
ceCheckDone:
    movem.l (sp)+,d0-d2/a3                          | movem doesn't change the flags
    rts

| A CE command TEST_READ / TEST_WRITE of the translated drive through PROTO_CMD_CE.
| d0.w: ID, d1.w: TEST_READ / TEST_WRITE, d2.l: bytes, d3.w: xor, a2: buffer (16 B header, then the write data / where
| the read data goes)
| -> d0.l: -1 no reply in 5 s, else protocol status << 8 | SCSI status (0 = all good)
ceCommand:
    movem.l d1-d7/a0-a1/a4-a5,-(sp)
    move.w  #13,(a2)                                | CDB length
    lsl.b   #5,d0
    or.b    #0x1f,d0
    move.b  d0,2(a2)                                | ID + ICD
    move.b  #0xa0,3(a2)                             | 13 byte command
    move.b  #'C',4(a2)
    move.b  #'E',5(a2)
    move.b  #HOSTMOD_TRANSLATED,6(a2)
    move.b  d1,7(a2)
    move.l  d2,d4                                   | byte count, 24 bit
    move.b  d4,10(a2)
    lsr.l   #8,d4
    move.b  d4,9(a2)
    lsr.l   #8,d4
    move.b  d4,8(a2)
    move.w  d3,d4                                   | xor
    move.b  d4,12(a2)
    lsr.w   #8,d4
    move.b  d4,11(a2)
    clr.b   13(a2)
    clr.w   14(a2)
    moveq   #8,d5                                   | payload words: the header...
    cmp.b   #TEST_WRITE,d1
    bne.s   ceCommandSend
    move.l  d2,d4                                   | ... + the write data
    addq.l  #1,d4
    lsr.l   #1,d4
    add.w   d4,d5
ceCommandSend:
    cmp.b   #TEST_READ,d1                           | read: through bootCeRead - MORE parts, data offset - into a2 + 16
    bne.s   ceCommandWrite
    movea.l a2,a5
    lea     16(a2),a4
    move.l  d2,d4
    bsr     bootCeRead
    bra.s   ceCommandDone
ceCommandWrite:
    bsr     nextToken                               | d1: token
    move.w  #CMD_CE,d0
    move.w  d5,d2
    movea.l a2,a0
    bsr     sendFrameBuf
    move.l  #CE_TIMEOUT,d0
    bsr     waitReplyTicks
    tst.l   d0
    bne.s   ceCommandDone                           | -1
    move.w  REPLY_STATUS,d0
    lsl.w   #8,d0
    move.b  REPLY_SCSI + 1,d0
    and.l   #0xffff,d0
ceCommandDone:
    movem.l (sp)+,d1-d7/a0-a1/a4-a5
    rts

| Sends a frame with the payload from memory: d0.w cmd, d1.l token, d2.w payload words, a0: payload
sendFrameBuf:
    movem.l d0-d7/a0-a1,-(sp)
    moveq   #0,d7
    move.w  d2,d7
    addq.l  #7,d7
    add.l   d7,PS_SENT(a6)
    move.l  #ROM3_BASE,d7
    move.w  #PROTO_MAGIC1,d7
    movea.l d7,a1
    tst.b   (a1)
    move.w  #PROTO_MAGIC2,d7
    movea.l d7,a1
    tst.b   (a1)
    move.w  d0,d6
    move.w  d0,d7
    movea.l d7,a1
    tst.b   (a1)
    swap    d1
    add.w   d1,d6
    move.w  d1,d7
    movea.l d7,a1
    tst.b   (a1)
    swap    d1
    add.w   d1,d6
    move.w  d1,d7
    movea.l d7,a1
    tst.b   (a1)
    add.w   d2,d6
    move.w  d2,d7
    movea.l d7,a1
    tst.b   (a1)
    subq.w  #1,d2
    bmi.s   sendFrameBufEnd
sendFrameBufLoop:
    move.w  (a0)+,d7
    add.w   d7,d6
    movea.l d7,a1
    tst.b   (a1)
    dbra    d2,sendFrameBufLoop
sendFrameBufEnd:
    move.w  d6,d7
    movea.l d7,a1
    tst.b   (a1)
    movem.l (sp)+,d0-d7/a0-a1
    rts

| one small ECHO frame - d2.w: words, d3.w: seed. Counts the result at a6.
oneEcho:
    movem.l d0-d7/a0-a1,-(sp)
    bsr     nextToken
    moveq   #CMD_ECHO,d0
    moveq   #0,d4
    bsr     sendFrame
    bsr     waitReply
    tst.l   d0
    bne.s   oneEchoTimeout
    tst.w   REPLY_STATUS
    bne.s   oneEchoBadStatus
    move.w  d2,d0
    add.w   d0,d0
    cmp.w   REPLY_LENGTH,d0
    bne.s   oneEchoBadStatus
    bsr     checkEcho
    tst.l   d0
    bne.s   oneEchoBadData
    addq.l  #1,PS_OK(a6)
    bra.s   oneEchoDone
oneEchoTimeout:
    addq.l  #1,PS_TIMEOUT(a6)
    bra.s   oneEchoDone
oneEchoBadData:
    addq.l  #1,PS_BADDATA(a6)
    bra.s   oneEchoDone

| the 1st bad status / length - d2.w: payload words of the frame
recordBadStatus:
    tst.w   PS_ERR(a6)
    bne.s   recordBadStatusDone
    move.w  #1,PS_ERR(a6)
    move.w  d2,PS_ERR_N(a6)
    move.w  #0xffff,PS_ERR_IDX(a6)
    move.w  d2,d0
    add.w   d0,d0
    move.w  d0,PS_ERR_WANT(a6)                      | length wanted
    move.w  REPLY_LENGTH,PS_ERR_GOT(a6)
    move.w  REPLY_STATUS,PS_ERR_STATUS(a6)
recordBadStatusDone:
    rts
oneEchoBadStatus:
    addq.l  #1,PS_BADSTATUS(a6)
    bsr     recordBadStatus
oneEchoDone:
    movem.l (sp)+,d0-d7/a0-a1
    rts

| -> d1.l: a new token - counter in the high word, its complement in the low word, so both words change every time
nextToken:
    move.w  PS_COUNTER(a6),d1
    addq.w  #1,d1
    move.w  d1,PS_COUNTER(a6)
    swap    d1
    move.w  PS_COUNTER(a6),d1
    not.w   d1
    rts

| Sends a frame: d0.w cmd, d1.l token, d2.w payload words, d3.w seed of the payload, d4.w: not 0 = wrong checksum.
| Payload word i: v = rol.w(v, 3) + $9E37, starting with v = seed. Each word W = a byte read of ROM3 + W.
sendFrame:
    movem.l d0-d7/a1,-(sp)
    moveq   #0,d7
    move.w  d2,d7
    addq.l  #7,d7                                   | 2 magic, cmd, 2 token, count, checksum
    add.l   d7,PS_SENT(a6)
    move.l  #ROM3_BASE,d7                           | d7: $00FBxxxx, the low word gets the word to send
    move.w  #PROTO_MAGIC1,d7
    movea.l d7,a1
    tst.b   (a1)
    move.w  #PROTO_MAGIC2,d7
    movea.l d7,a1
    tst.b   (a1)
    move.w  d0,d6                                   | d6: checksum
    move.w  d0,d7
    movea.l d7,a1
    tst.b   (a1)
    swap    d1                                      | token high
    add.w   d1,d6
    move.w  d1,d7
    movea.l d7,a1
    tst.b   (a1)
    swap    d1                                      | token low
    add.w   d1,d6
    move.w  d1,d7
    movea.l d7,a1
    tst.b   (a1)
    add.w   d2,d6                                   | count
    move.w  d2,d7
    movea.l d7,a1
    tst.b   (a1)
    move.w  d3,d5                                   | d5: payload generator
    subq.w  #1,d2
    bmi.s   sendFrameEnd
sendFramePayload:
    rol.w   #3,d5
    add.w   #0x9e37,d5
    add.w   d5,d6
    move.w  d5,d7
    movea.l d7,a1
    tst.b   (a1)
    dbra    d2,sendFramePayload
sendFrameEnd:
    tst.w   d4
    beq.s   sendFrameChecksum
    eor.w   #1,d6
sendFrameChecksum:
    move.w  d6,d7
    movea.l d7,a1
    tst.b   (a1)
    movem.l (sp)+,d0-d7/a1
    rts

| d1.l: token -> d0.l: 0 when the reply came, -1 after 2 s
waitReply:
    move.l  #REPLY_TIMEOUT,d0
| d1.l: token, d0.l: timeout in 5 ms ticks -> d0.l: 0 when the reply came, -1 after the timeout
waitReplyTicks:
    add.l   HZ200.w,d0
waitReplyLoop:
    cmp.l   REPLY_TOKEN,d1
    beq.s   waitReplyOk
    cmp.l   HZ200.w,d0
    bhi.s   waitReplyLoop
    moveq   #-1,d0
    rts
waitReplyOk:
    moveq   #0,d0
    rts

| d2.w: words, d3.w: seed -> d0.l: count of reply data words that differ from the payload
checkEcho:
    movem.l d2-d5/a1,-(sp)
    movea.l #REPLY_DATA,a1
    move.w  d3,d5
    moveq   #0,d0
    subq.w  #1,d2
    bmi.s   checkEchoDone
checkEchoLoop:
    rol.w   #3,d5
    add.w   #0x9e37,d5
    cmp.w   (a1)+,d5
    beq.s   checkEchoNext
    addq.l  #1,d0
    tst.w   PS_ERR(a6)                              | keep the 1st wrong word
    bne.s   checkEchoNext
    move.w  #1,PS_ERR(a6)
    move.w  d5,PS_ERR_WANT(a6)
    move.w  -2(a1),PS_ERR_GOT(a6)
    move.w  REPLY_STATUS,PS_ERR_STATUS(a6)
    move.l  a1,d4
    sub.l   #REPLY_DATA + 2,d4
    lsr.l   #1,d4
    move.w  d4,PS_ERR_IDX(a6)
    move.w  2(sp),PS_ERR_N(a6)                      | d2 as saved by movem (the low word of the 1st long)
checkEchoNext:
    dbra    d2,checkEchoLoop
checkEchoDone:
    movem.l (sp)+,d2-d5/a1
    rts

| Read speed of the reply window: 16 x 16 kB with move.l, without stores ("read") and copied to a RAM buffer ("copy",
| the driver's loop). 256 kB each, timed as one block: kB/s = 256 * 200 / ticks.
readSpeedTest:
    movem.l d0-d7/a0-a2,-(sp)
    lea     msgReadSpeed(pc),a0
    bsr     print
    move.l  HZ200.w,d5
    moveq   #15,d6
readSpeedLoop:
    bsr     rawRead
    dbra    d6,readSpeedLoop
    sub.l   HZ200.w,d5
    neg.l   d5
    move.l  d5,d1
    bsr     printKb256
    lea     msgCopySpeed(pc),a0
    bsr     print

    move.l  #16384,-(sp)                            | the RAM buffer
    move.w  #0x48,-(sp)                             | Malloc()
    trap    #1
    addq.l  #6,sp
    tst.l   d0
    beq.s   readSpeedNoMem
    movea.l d0,a2
    move.l  HZ200.w,d5
    moveq   #15,d6
copySpeedLoop:
    bsr     rawCopy
    dbra    d6,copySpeedLoop
    sub.l   HZ200.w,d5
    neg.l   d5
    move.l  d5,d1
    bsr     printKb256
    move.l  a2,-(sp)
    move.w  #0x49,-(sp)                             | Mfree()
    trap    #1
    addq.l  #6,sp
    bra.s   readSpeedEnd
readSpeedNoMem:
    lea     msgNoMem(pc),a0
    bsr     print
readSpeedEnd:
    lea     msgKbs(pc),a0
    bsr     print
    movem.l (sp)+,d0-d7/a0-a2
    rts

| d1.l: ticks of 256 kB -> prints the kB/s
printKb256:
    movem.l d0-d1,-(sp)
    tst.l   d1
    bne.s   printKb256Div
    moveq   #1,d1
printKb256Div:
    move.l  #256 * 200,d0
    divu    d1,d0
    and.l   #0xffff,d0
    bsr     printDec
    movem.l (sp)+,d0-d1
    rts

| copies 16 kB of the reply window to (a2) with move.l
rawCopy:
    movem.l d1/a1-a2,-(sp)
    movea.l #REPLY_DATA,a1
    move.w  #16384 / 32 - 1,d1
rawCopyLoop:
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    move.l  (a1)+,(a2)+
    dbra    d1,rawCopyLoop
    movem.l (sp)+,d1/a1-a2
    rts

| reads 16 kB of the reply window with move.l, no stores
rawRead:
    movem.l d0-d1/a1,-(sp)
    movea.l #REPLY_DATA,a1
    move.w  #16384 / 32 - 1,d1
rawReadLoop:
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    move.l  (a1)+,d0
    dbra    d1,rawReadLoop
    movem.l (sp)+,d0-d1/a1
    rts

| ------------------------------------------------------------------------------------------------------------------------
| console - BIOS only, works at boot too

| a0: 0 terminated string
print:
    movem.l d0-d2/a0-a2,-(sp)
    movea.l a0,a2
printLoop:
    moveq   #0,d0
    move.b  (a2)+,d0
    beq.s   printDone
    bsr.s   putChar
    bra.s   printLoop
printDone:
    movem.l (sp)+,d0-d2/a0-a2
    rts

| d0.b: char
putChar:
    movem.l d0-d2/a0-a2,-(sp)
    move.w  d0,-(sp)
    move.w  #2,-(sp)                                | CON:
    move.w  #3,-(sp)                                | Bconout()
    trap    #13
    addq.l  #6,sp
    movem.l (sp)+,d0-d2/a0-a2
    rts

| d0.l: value, printed as 8 hex digits
printHex:
    movem.l d0-d2,-(sp)
    move.l  d0,d1
    moveq   #7,d2
printHexLoop:
    rol.l   #4,d1
    move.w  d1,d0
    and.w   #0xf,d0
    add.w   #'0',d0
    cmp.w   #'9',d0
    bls.s   printHexDigit
    addq.w  #7,d0                                   | 'A' - '9' - 1
printHexDigit:
    bsr.s   putChar
    dbra    d2,printHexLoop
    movem.l (sp)+,d0-d2
    rts

| d0.l: value, printed in decimal (32 bit: the high and the low word divided separately)
printDec:
    movem.l d0-d2/a0,-(sp)
    lea     -12(sp),sp
    movea.l sp,a0
    lea     12(a0),a0
    clr.b   -(a0)
printDecLoop:
    move.l  d0,d1
    clr.w   d1
    swap    d1                                      | d1: high word
    divu    #10,d1                                  | d1: rest : high / 10
    move.w  d1,d2                                   | d2: high / 10
    move.w  d0,d1                                   | d1: rest : low word
    divu    #10,d1                                  | d1: digit : (rest:low) / 10 - fits, rest < 10
    swap    d2
    move.w  d1,d2                                   | d2: value / 10
    swap    d1
    add.b   #'0',d1
    move.b  d1,-(a0)
    move.l  d2,d0
    bne.s   printDecLoop
    bsr     print
    lea     12(sp),sp
    movem.l (sp)+,d0-d2/a0
    rts

| d0.b: value, printed as 2 hex digits
printHex2:
    movem.l d0-d2,-(sp)
    move.b  d0,d1
    moveq   #1,d2
printHex2Loop:
    rol.b   #4,d1
    move.b  d1,d0
    and.w   #0xf,d0
    add.w   #'0',d0
    cmp.w   #'9',d0
    bls.s   printHex2Digit
    addq.w  #7,d0
printHex2Digit:
    bsr     putChar
    dbra    d2,printHex2Loop
    movem.l (sp)+,d0-d2
    rts

| d0.w: value, printed as 4 hex digits
printHex4:
    movem.l d0-d2,-(sp)
    move.w  d0,d1
    moveq   #3,d2
printHex4Loop:
    rol.w   #4,d1
    move.w  d1,d0
    and.w   #0xf,d0
    add.w   #'0',d0
    cmp.w   #'9',d0
    bls.s   printHex4Digit
    addq.w  #7,d0
printHex4Digit:
    bsr     putChar
    dbra    d2,printHex4Loop
    movem.l (sp)+,d0-d2
    rts

| Z clear when a key is waiting
keyPressed:
    movem.l d1-d2/a0-a2,-(sp)
    move.w  #2,-(sp)
    move.w  #1,-(sp)                                | Bconstat()
    trap    #13
    addq.l  #4,sp
    movem.l (sp)+,d1-d2/a0-a2
    tst.w   d0
    rts

keyGet:
    movem.l d1-d2/a0-a2,-(sp)
    move.w  #2,-(sp)
    move.w  #2,-(sp)                                | Bconin()
    trap    #13
    addq.l  #4,sp
    movem.l (sp)+,d1-d2/a0-a2
    rts

| ------------------------------------------------------------------------------------------------------------------------
msgBanner:      .asciz  "\r\nCosmosEx cart - bus test (ROM3 + ROM4)\r\n"
msgPass:        .asciz  "pass "
msgColon:       .asciz  ": "
msgOk:          .asciz  "OK"
msgErrors:      .asciz  " errors, 1st at $"
msgRead:        .asciz  " read $"
msgExpected:    .asciz  " want $"
msgSpeed:       .asciz  ", "
msgKbs:         .asciz  " kB/s\r\n"
msgPressKey:    .asciz  "press a key\r\n"
msgProto:       .asciz  "protocol: "
msgProtoOk:     .asciz  " of "
msgProtoTimeouts: .asciz " ECHO OK, timeouts "
msgProtoBadData: .asciz ", bad data "
msgProtoBadStatus: .asciz ", bad status "
msgCrLf:        .asciz  "\r\n"
msgSend:        .asciz  "send "
msgReadSpeed:   .asciz  "read "
msgCopySpeed:   .asciz  " kB/s, copy to RAM "
msgNoMem:       .asciz  "(no memory)"
msgBadChk:      .asciz  "bad checksum frame: "
msgOkCrLf:      .asciz  "OK\r\n"
msgFailed:      .asciz  "FAILED\r\n"
msgTimeout:     .asciz  "timeout\r\n"
msgInfo:        .asciz  "pico: "
msgInfoNames:   .asciz  "ok "
                .asciz  ", bad chk "
                .asciz  ", too long "
                .asciz  ", dropped "
                .asciz  "\r\n  ring full "
                .asciz  ", ROM3 w "
                .asciz  ", odd "
                .asciz  ", late "
msgSent:        .asciz  "sent words "
msgCe:          .asciz  "CE host: "
msgTo:          .asciz  "to"
msgNc:          .asciz  "nc"
msgDash:        .asciz  "--"
msgBd:          .asciz  "bd"
msgCeId:        .asciz  "OK, translated drive"
msgCeRead:      .asciz  "CE TEST_READ 32k: "
msgCeWrite:     .asciz  "CE TEST_WRITE 32k: "
msgCeErrors:    .asciz  " kB/s, errors "
msgErr1:        .asciz  "1st bad: n "
msgErr2:        .asciz  " idx $"
msgErr3:        .asciz  " want $"
msgErr4:        .asciz  " got $"
msgErr5:        .asciz  " status "
    .even

cartEnd:
