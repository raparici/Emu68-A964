; Copyright © 2026 Ruben Aparicio (@raparici)
; SPDX-License-Identifier: MPL-2.0
;
; The CPU-local RAM board's autoconfig ROM: its DiagPoint adds the memory to exec's list.

	machine	68000

LVO_TypeOfMem		equ	-534
LVO_AddMemList		equ	-618
EXEC_MemList		equ	$142		; struct List: lh_Head
LN_PRI			equ	9
MH_LOWER		equ	20
MH_UPPER		equ	24
MEMF_PUBLIC		equ	$00000001
MEMF_CHIP		equ	$00000002
MEMF_FAST		equ	$00000004
DAC_BINDTIME		equ	$80
DAC_WORDWIDE		equ	$10

RDY_OFF			equ	$1C0
RDY_MAGIC		equ	$4350524C	; 'CPRL'

ROMBASE:
	dc.b	$90,$00, $60,$00, $f0,$00, $c0,$00
	dc.b	$a0,$00, $f0,$00, $f0,$00, $f0,$00	; er_Flags / reserved (as fpresident / bigmigHD)
	dc.b	$90,$00, $d0,$00, $90,$00, $20,$00	; er_Manufacturer 0x626D ("bm")  ($10..$16)
	dc.b	$b0,$00, $c0,$00, $a0,$00, $f0,$00	; er_SerialNumber hi  ($18..$1e) -> "CP"
	dc.b	$a0,$00, $d0,$00, $b0,$00, $30,$00	; er_SerialNumber lo  ($20..$26) -> "RL"
	dc.b	$f0,$00, $f0,$00, $70,$00, $f0,$00
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $30..$36
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $38..$3e
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $40..$46
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $48..$4e
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $50..$56
	dc.b	$f0,$00, $f0,$00, $f0,$00, $f0,$00	; $58..$5e
	dcb.b	$80-(*-ROMBASE),0			; $60..$7f

DiagArea:
	dc.b	DAC_BINDTIME|DAC_WORDWIDE
	dc.b	0					; da_Flags
	dc.w	DiagCopyEnd-DiagArea			; da_Size: the header, the code and the name
	dc.w	DiagPoint-DiagArea			; da_DiagPoint
	dc.w	BootPoint-DiagArea			; da_BootPoint: a bare rts (not bootable)
	dc.w	MemName-DiagArea			; da_Name
	dc.w	0					; da_Reserved01
	dc.w	0					; da_Reserved02

DiagPoint:
	movem.l	d1-d3/a0-a1/a5-a6,-(sp)
	movea.l	a0,a5
	cmpi.l	#RDY_MAGIC,RDY_OFF(a5)
	bne.s	.out				; the firmware has not mapped the region: add nothing
	move.l	RDY_OFF+4(a5),d3
	movea.l	$4.w,a6				; ExecBase
	movea.l	d3,a1
	jsr	LVO_TypeOfMem(a6)
	tst.l	d0
	bne.s	.out				; already listed: add nothing (idempotent)
	moveq	#-1,d2				; pri when the Z3 RAM's MemHeader is not found
	move.l	RDY_OFF+12(a5),d1		; the Z3 RAM board's base ...
	beq.s	.add
	addi.l	#$1000,d1			; ... + 4 KB: inside its MemHeader's [mh_Lower, mh_Upper)
	movea.l	EXEC_MemList(a6),a0		; lh_Head
.walk:	move.l	(a0),d0
	beq.s	.add
	cmp.l	MH_LOWER(a0),d1
	bcs.s	.next				; below mh_Lower
	cmp.l	MH_UPPER(a0),d1
	bcc.s	.next				; at or above mh_Upper
	move.b	LN_PRI(a0),d2
	ext.w	d2
	ext.l	d2
	subq.l	#1,d2				; one below the Z3 RAM
	cmpi.l	#-128,d2
	bge.s	.add
	moveq	#-128,d2
	bra.s	.add
.next:	movea.l	d0,a0
	bra.s	.walk
.add:	move.l	RDY_OFF+8(a5),d0		; size
	moveq	#MEMF_FAST|MEMF_PUBLIC,d1
	movea.l	d3,a0
	lea	MemName-DiagArea(a2),a1		; the name, in the DiagArea copy Kickstart keeps
	jsr	LVO_AddMemList(a6)
.out:	movem.l	(sp)+,d1-d3/a0-a1/a5-a6
	moveq	#1,d0
	rts

BootPoint:
	rts

MemName:
	dc.b	"BigMig CPU RAM",0
	even
DiagCopyEnd:
	dc.b	"$VER: bigmig.cpuramlow 1.0 (20.12.2026)",0
	even

	ifgt	(*-ROMBASE)-RDY_OFF
	fail	"the code overruns the ready block"
	endc
	dcb.b	RDY_OFF-(*-ROMBASE),0
RdyBlock:
	dc.l	0,0,0,0
RomEnd:
