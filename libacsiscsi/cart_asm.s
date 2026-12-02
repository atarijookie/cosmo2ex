| Cartridge port (ce_pico_cart) - the fast loops of cart.c: sending a frame, copying the reply data.
|
| The Atari can't write to the cartridge port: a 16 bit word W is sent as a byte read of $FB0000 + W (ROM3), the Pico
| sees the address. The reply data comes from ROM4 ($FA4200). Protocol: ce_pico_cart/cart_protocol.h.
|
| 68000 code, C calling convention of m68k-atari-mint-gcc (all the arguments as longs on the stack, d0-d1 / a0-a1 free).

    .equ    ROM3_BASE,      0xfb0000
    .equ    REPLY_DATA,     0xfa4200
    .equ    PROTO_MAGIC1,   0xca7e
    .equ    PROTO_MAGIC2,   0x5ec7

    .globl  _cartSendFrame
    .globl  _cartCopyIn
    .text

| sends the word in d7.w: d7 high word must be $00FB
    .macro  SENDW
    movea.l d7,a1
    tst.b   (a1)
    .endm

| void cartSendFrame(uint32_t cmd, uint32_t token, const uint8_t* hdr, uint32_t hdrBytes, const uint8_t* data, uint32_t dataBytes)
|   hdr: even address (or hdrBytes 0), hdrBytes even; data: any address, dataBytes even; payload = hdr + data
_cartSendFrame:
    movem.l d2-d7/a2-a3,-(sp)                       | 32 B
    move.l  36(sp),d0                               | cmd
    move.l  40(sp),d1                               | token
    movea.l 44(sp),a2                               | hdr
    move.l  48(sp),d2                               | hdrBytes
    movea.l 52(sp),a3                               | data
    move.l  56(sp),d3                               | dataBytes

    move.l  #ROM3_BASE,d7
    move.w  #PROTO_MAGIC1,d7
    SENDW
    move.w  #PROTO_MAGIC2,d7
    SENDW

    move.w  d0,d6                                   | d6: checksum
    move.w  d0,d7
    SENDW
    swap    d1                                      | token high
    add.w   d1,d6
    move.w  d1,d7
    SENDW
    swap    d1                                      | token low
    add.w   d1,d6
    move.w  d1,d7
    SENDW
    move.l  d2,d4                                   | payload words
    add.l   d3,d4
    lsr.l   #1,d4
    add.w   d4,d6
    move.w  d4,d7
    SENDW

    lsr.l   #1,d2                                   | the header words
    subq.w  #1,d2
    bmi.s   sfData
sfHdr:
    move.w  (a2)+,d7
    add.w   d7,d6
    SENDW
    dbra    d2,sfHdr

sfData:
    lsr.l   #1,d3                                   | the data words
    beq.s   sfEnd
    move.l  a3,d5
    btst    #0,d5
    bne.s   sfDataOdd
    move.w  d3,d5                                   | even buffer: 4 words per loop (~24 cycles a word instead of ~34)
    lsr.w   #2,d5
    beq.s   sfDataRest
    subq.w  #1,d5
sfData4:
    move.w  (a3)+,d7
    add.w   d7,d6
    movea.l d7,a1
    tst.b   (a1)
    move.w  (a3)+,d7
    add.w   d7,d6
    movea.l d7,a1
    tst.b   (a1)
    move.w  (a3)+,d7
    add.w   d7,d6
    movea.l d7,a1
    tst.b   (a1)
    move.w  (a3)+,d7
    add.w   d7,d6
    movea.l d7,a1
    tst.b   (a1)
    dbra    d5,sfData4
sfDataRest:
    and.w   #3,d3
    beq.s   sfEnd
    subq.w  #1,d3
sfDataEven:
    move.w  (a3)+,d7
    add.w   d7,d6
    SENDW
    dbra    d3,sfDataEven
    bra.s   sfEnd
sfDataOdd:                                          | odd buffer: the words made of 2 byte reads
    subq.w  #1,d3
sfDataOddLoop:
    move.b  (a3)+,d5
    lsl.w   #8,d5
    move.b  (a3)+,d5
    move.w  d5,d7
    add.w   d7,d6
    SENDW
    dbra    d3,sfDataOddLoop

sfEnd:
    move.w  d6,d7                                   | checksum
    SENDW
    movem.l (sp)+,d2-d7/a2-a3
    rts

| void cartCopyIn(uint8_t* dst, uint32_t offset, uint32_t bytes) - from the reply data area (ROM4 $FA4200 + offset),
| bytes <= 48640. Even destination: 32 B blocks with move.l, then longs, then bytes.
| Not movem.l: its long runs of back to back cartridge reads (22 words) came back with wrong data on a real ST, while
| move.l (2 back to back reads, then RAM cycles) is fine - see ce_pico_cart/TODO.md.
_cartCopyIn:
    move.l  a2,-(sp)
    movea.l 8(sp),a2                                | dst
    move.l  12(sp),d0                               | offset
    movea.l #REPLY_DATA,a0
    adda.l  d0,a0
    move.l  16(sp),d0                               | bytes
    beq.s   ciDone
    move.l  a2,d1
    btst    #0,d1
    bne.s   ciBytes

    move.l  d0,d1                                   | 32 B blocks
    lsr.l   #5,d1
    beq.s   ciLongs
    subq.w  #1,d1
ciBlock:
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    move.l  (a0)+,(a2)+
    dbra    d1,ciBlock
ciLongs:
    move.w  d0,d1                                   | longs of the rest
    and.w   #31,d1
    lsr.w   #2,d1
    beq.s   ciTail
    subq.w  #1,d1
ciLong:
    move.l  (a0)+,(a2)+
    dbra    d1,ciLong
ciTail:
    and.w   #3,d0
    beq.s   ciDone
    bra.s   ciByteGo
ciBytes:                                            | odd destination: bytes only
    move.w  d0,d1
    subq.w  #1,d1
ciByteOdd:
    move.b  (a0)+,(a2)+
    dbra    d1,ciByteOdd
    bra.s   ciDone
ciByteGo:
    subq.w  #1,d0
ciByte:
    move.b  (a0)+,(a2)+
    dbra    d0,ciByte
ciDone:
    movea.l (sp)+,a2
    rts
