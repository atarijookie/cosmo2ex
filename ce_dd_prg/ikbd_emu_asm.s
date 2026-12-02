| Calls of the TOS IKBD vectors for ikbd_emu.c - from the VBL, as the ACIA interrupt would call them: interrupts raised
| to IPL 6 (no real IKBD packet in the middle of ours), all registers kept (the handlers may use any of them).

    .globl  _ikbdCallPacketVec
    .globl  _ikbdCallKbdVec
    .globl  _ikbdIplHigh
    .globl  _ikbdIplRestore
    .text

| void ikbdCallPacketVec(void *vec, uint8_t *packet) - mousevec / joyvec, a0 = packet
_ikbdCallPacketVec:
    movem.l d0-d7/a0-a6,-(sp)               | 60 B
    move.l  64(sp),a1                       | vec
    move.l  68(sp),a0                       | packet
    move.w  sr,-(sp)
    ori.w   #0x0600,sr                      | IPL 6
    jsr     (a1)
    move.w  (sp)+,sr
    movem.l (sp)+,d0-d7/a0-a6
    rts

| void ikbdCallKbdVec(void *vec, uint16_t scancode, void *iorec) - kbdvec, d0.b = scancode, a0 = keyboard iorec
| (gcc passes the uint16_t as a long on the stack - the low word at +2)
_ikbdCallKbdVec:
    movem.l d0-d7/a0-a6,-(sp)               | 60 B
    move.l  64(sp),a1                       | vec
    moveq   #0,d0
    move.w  70(sp),d0                       | scancode
    move.l  72(sp),a0                       | iorec
    move.w  sr,-(sp)
    ori.w   #0x0600,sr                      | IPL 6
    jsr     (a1)
    move.w  (sp)+,sr
    movem.l (sp)+,d0-d7/a0-a6
    rts

| uint16_t ikbdIplHigh(void) - IPL 6 (keyboard / MIDI ACIA blocked), returns the old SR
_ikbdIplHigh:
    moveq   #0,d0
    move.w  sr,d0
    ori.w   #0x0600,sr
    rts

| void ikbdIplRestore(uint16_t sr) - back to the SR from ikbdIplHigh() (a long on the stack, the word at +2)
_ikbdIplRestore:
    move.w  6(sp),sr
    rts
