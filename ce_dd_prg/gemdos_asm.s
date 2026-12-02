| Simple GEMDOS handler
| Miro Kropacek, 2013 & 2014
| miro.kropacek@gmail.com
| Small fixes: George Nakos 2014
| ggn.dbug@gmail.com

	.globl	_gemdos_handler
	.globl	_gemdos_table
	.globl	_old_gemdos_handler
	.globl	_useOldGDHandler
	.globl	_pexec_postProc
    .globl  _pexec_callOrig
    .globl  _ptermresSeen
    
| ------------------------------------------------------
	.text
| ------------------------------------------------------

	.ascii	"XBRA"
	.ascii	"CEDD"
_old_gemdos_handler:
	.long	0

| GEMDOS call looks on the stack like this:
| paramN
| :
| param2
| param1
| function number
| return address (long)
| stack frame (word)	<--- (sp)

_gemdos_handler:
	tst.w	_useOldGDHandler
	bne.b	callOriginalHandler
	
	lea		6(sp),a0						| a0 points to the function number for 68000
	add.w	_trap_extra_offset,a0			| a0 points to the function number for 68000/68030 now
											| (we have to do this becuase the 68030 stack frame is
											|  different than the 68000, 6 bytes vesus 8. So we add
											|  either 0 or 2)
	btst.b	#5,(sp)					        | check the S bit in the stack frame
	bne.b	gemdos_call
	move	usp,a0					        | if not called from SV, take params from the user stack

gemdos_call:
	move.w	(a0)+,d0				        | fn
	cmp.w	#0x100,d0				        | number of entries in the function table
	bhs.b	callOriginalHandler		        | >=0x100 are MiNT functions

   	cmp.w   #0x0031,d0                      | Ptermres()? Note it (the program stays resident, gemdos_pexec.c must
	bne.b   notPtermres                     | not free its memory), then the original handler - it doesn't return
	st      _ptermresSeen
	bra.b   callOriginalHandler
notPtermres:
   	cmp.w   #0x004b,d0                      | Pexec()?
	bne.b   callCustomHandlerNotPexec       | not Pexec(), just call the custom handler

    bra     callCustomHandlerForPexec



|============================================    
| This short piece of code calls the original GEMDOS handler.    

callOriginalHandler:
    clr.w   _useOldGDHandler                | ensure that is our handler still alive after the call (which may not return).
	move.l  _old_gemdos_handler(pc),-(sp)	| Fake a return
	rts		                                | to old code.

    
|============================================    
| Following code calls custom handler for any GEMDOS function other than Pexec() (they don't need any special processing).

callCustomHandlerNotPexec:                  |    
	add.w	d0,d0							| fn*4 because it's a function pointer table
	add.w	d0,d0							|
	ext.l	d0								| zero d0's upper word
	add.l	#_gemdos_table,d0				| get the pointer to custrom handlers table

	exg		a0,d0
	tst.l	(a0)
	beq.b   callOriginalHandler             | if A0 == NULL, we don't have custom handler and use original handler
	
	move.l	(a0),a0							| custom function pointer

| The custom handlers run on our own stack: the supervisor stack of the calling program can be very small (on TT it
| was overflowed by Fread -> ... -> scsiCmdTT, crashing randomly when an interrupt came on top of it).
| Only the outermost call switches to it. A nested call (handler -> original TOS function -> BIOS call handled by us
| again) comes on TOS' own stack while our stack is still in use by the outer call, so it stays on the stack it came on.
	movem.l d1/d2/a1/a2,saveregs			| temp save - d1 is needed now
	move.l	sp,d1							| d1 = stack of the caller
	tst.w	_ce_stack_depth					| nested call? stay on the current stack
	bne.b	gd_stackReady
	lea		_ce_stack_top,sp				| outermost call - switch to our stack
gd_stackReady:
	addq.w	#1,_ce_stack_depth
	move.l	d1,-(sp)						| stack of the caller, to return to it
	movem.l saveregs,d1/d2/a1/a2			| original values back...
	movem.l d1/d2/a1/a2,-(sp)				| ...and keep them on the stack (required by TOS versions earlier than 2), nesting safe

	move.l	d0,-(sp)						| param #1: stack pointer with function params
	jsr     (a0)                            | call the custom handler
    addq.l  #4,sp

	movem.l (sp)+,d1/d2/a1/a2				| restore registers
	subq.w	#1,_ce_stack_depth
	move.l	(sp),sp							| back to stack of the caller

    rte                                     | return from exception, d0 contains return code

    
|============================================    
callCustomHandlerForPexec:    
	cmpi.w  #0,(a0)					        | PE_LOADGO?
	beq.b   handleThisPexec 		        | this is PE_LOADGO, handle it!

	cmpi.w  #3,(a0)					        | PE_LOAD?
	beq.b   handleThisPexec 		        | this is PE_LOAD, handle it!

    bra.b   callOriginalHandler             | this is not PE_LOADGO and PE_LOAD, so call the original Pexec()
    
handleThisPexec:                            
| If we got here, it's Pexec() with PE_LOADGO or PE_LOAD.
| In the C part set the pexec_postProc to non-zero at the end of the handler 
| *AFTER* you called any GEMDOS functions, and it will call the original Pexec() with PE_GO param.

	add.w   d0,d0                           | fn*4 because it's a function pointer table
	add.w   d0,d0                           |
	ext.l	d0								| zero d0's upper word
	add.l  #_gemdos_table,d0				| get the pointer to custrom handlers table
   
	exg		a0,d0 
	tst.l   (a0)
	beq.b   callOriginalHandler             | if we don't have custom (Pexec) handler, call original handler
    
	movea.l (a0),a0
	move.l  d0,pexecParams                  | remember where the caller's params are (user or supervisor stack)
	movem.l d1/d2/a1/a2,-(sp)				| save registers (required by TOS versions earlier than 2) - on the stack, the
											| C part does nested GEMDOS calls, which use saveregs
	move.l  d0,-(sp)                        | param #1: stack pointer with function params
	jsr     (a0)                            | call the custom handler
    addq.l  #4,sp
	movem.l (sp)+,d1/d2/a1/a2				| restore registers (required by TOS versions earlier than 2)

afterCustomPexecCall:
    
    tst.w   _pexec_callOrig                 | if this is set to non-zero, call original handler now - when the C code didn't handle it and we should try it with original handler.
    bne.b   callOriginalPexec

	tst.w   _pexec_postProc                 | should we now do the post-process of PE_LOADGO by calling PE_GO?
	bne.b   callPexecGo                     | yes, call Pexec()
	
    rte                                     | return from exception, d0 contains return code
    
callPexecGo:    
| The original call was Pexec(PE_LOADGO), the Pexec(PE_LOAD) part was done in C code.
| Now this asm part will call Pexec(PE_GOTHENFREE) - the child owns its memory and TOS frees it when it ends (as SidecarT).
| The C code sets pexec_postProc only when TOS has PE_GOTHENFREE (TOS 1.04+), otherwise it runs the child itself.
|
| Transform from: int32_t Pexec (0, int8_t *name, int8_t *cmdline, int8_t *env);
|             to: int32_t Pexec (6, 0L, PD *basepage, 0L);
| The params are rewritten where the caller put them - on the user stack when called from user mode (desktop, most
| programs), not in our exception frame.

	clr.w   _pexec_postProc                 | clear the pexec_postProc flag

	move.l  pexecParams,a0                  | a0 = pointer to the caller's params (mode is the first one)
	move.w  #6,(a0)                         | set mode to PE_GOTHENFREE
	clr.l   2(a0)                           | fname = 0
	move.l  d0,6(a0)                        | cmdline = pointer to base page
	clr.l   10(a0)                          | envstr = 0
	bra     callOriginalHandler             | ...and jump to old handler, it will take the params from the same place
    
|------------------
callOriginalPexec:    
    clr.w   _pexec_callOrig                 | clear flag that original pexec should be called
    bra     callOriginalHandler             | ...and jump to old handler
    
|============================================     
    
	.data
_pexec_postProc:    dc.w    0       | 1 = post-process PE_LOADGO
_pexec_callOrig:    dc.w    0       | 1 = after custom handler call original Pexec (no post processing)
_ptermresSeen:      dc.b    0       | non-zero = a Ptermres() went through since gemdos_pexec.c cleared it
	.even
pexecParams:        dc.l    0       | pointer to the params of the Pexec() being handled

	.bss
saveregs:			ds.l	4		| d1/d2/a1/a2 temp space

| private stack for the GEMDOS and BIOS handlers (also used by bios_asm.s); in BSS, so it doesn't make the driver file bigger
	.globl	_ce_stack_top
	.globl	_ce_stack_depth
	.even
_ce_stack_depth:	ds.w	1		| nesting depth of GEMDOS / BIOS handler calls - only the outermost one switches the stack
	.even
_ce_stack:			ds.b	8192
_ce_stack_top:
