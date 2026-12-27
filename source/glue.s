@ glue.s - MariaAdvance memory handlers. In: addy (r12) = 6502 address, writes: r0 = value.
@ Reads return r0. r3-r11 and addy are kept.
#include "M6502.i"
	.syntax unified
	.arm
	.section .iwram, "ax", %progbits

@ ---- zero page $00-$3F (TIA and MARIA registers) ----
	.global marZpRead
	.global marZpReadI
	.global marZpReadS
	.global marZpWrite
	.global marZpWriteI
marZpReadI:
	mov r0,addy,lsr#24
	b regRead
marZpRead:
	mov r0,addy
regRead:					@ r0 = register $00-$3F; uses r1, r2
	cmp r0,#0x28
	beq mstatRead
	ldr r1,=mregs
	ldrb r0,[r1,r0]
	bx lr
mstatRead:
	ldr r1,=mstat
	ldrb r0,[r1]
	bx lr
marZpReadS:
	str lr,[sp,#-4]!
	mov r0,addy
	bl regRead
	ldr lr,[sp],#4
	mov r0,r0,lsl#24
	mov m6502nz,r0,asr#24
	bx lr

marZpWriteI:
	mov r1,addy,lsr#24
	b regWrite
marZpWrite:
	mov r1,addy
regWrite:					@ r0 = value, r1 = register $00-$3F
	cmp r1,#0x24
	beq 1f					@ WSYNC: wait for the end of the line
	cmp r1,#0x20
	blo tiaSound
	ldr r2,=mregs
	strb r0,[r2,r1]
	cmp r1,#0x20				@ $20 is the background colour
	beq 2f
	tst r1,#3					@ $24, $28 ... $3C are not colours
	beq 3f
2:
	ldr r2,=palDirty
	strb r1,[r2]
cutHere:					@ what comes after this line shows the change: run only to its end
	ldr r2,=runLines
	ldr r2,[r2]
	cmp r2,#1
	bxeq lr
	movs r2,cycles,asr#CYC_SHIFT
	bxle lr
	stmfd sp!,{r0,r3,r12,lr}
	mov r0,r2
	bl cutLine
	sub cycles,cycles,r0,lsl#CYC_SHIFT
	ldmfd sp!,{r0,r3,r12,lr}
	bx lr
1:
waitLine:					@ wait for the end of the line
	str lr,[sp,#-4]!
	bl cutHere
	ldr lr,[sp],#4
	cmp cycles,#0
	andge cycles,cycles,#CYC_MASK
	bx lr
3:	cmp r1,#0x3C				@ CTRL and the character base
	cmpne r1,#0x34
	beq cutHere
	bx lr
tiaSound:					@ $15-$1A are the sound registers
	sub r1,r1,#0x15
	cmp r1,#6
	bxhs lr
	stmfd sp!,{r0,r1,r2,r3,r12,lr}
	mov r2,r0
	mov r0,r1				@ register 0-5
	mov r1,r2				@ value
	mov r2,cycles
	bl tiaWrite
	ldmfd sp!,{r0,r1,r2,r3,r12,lr}
	bx lr

@ ---- a short backward branch was taken: the same place and state as last time means "waiting" ----
	.global spinCheck
spinCheck:
	cmn r0,#3
	beq delayLoop
	ldr r0,=spinState
	orr r1,m6502a,m6502x,lsr#8
	orr r1,r1,m6502y,lsr#16
	ldmia r0,{r2,r12}
	cmp r2,m6502pc
	cmpeq r12,r1
	ldreq r2,[r0,#8]
	cmpeq r2,m6502nz
	str m6502pc,[r0]
	str r1,[r0,#4]
	str m6502nz,[r0,#8]
	bxne lr
	ldr r1,[r0,#16]				@ nothing changed in the registers: does the loop only read?
	cmp r1,m6502pc				@ (the last loop that does not, and the last that does)
	bxeq lr
	ldr r1,[r0,#12]
	cmp r1,m6502pc
	beq 1f
	stmfd sp!,{r0,r3,r12,lr}
	mov r0,m6502pc
	bl onlyReads
	cmp r0,#0
	ldmfd sp!,{r0,r3,r12,lr}
	streq m6502pc,[r0,#16]
	bxeq lr
	str m6502pc,[r0,#12]
1:
	ldr r1,=spinIo				@ waiting for the timer: only to the end of the line
	ldrb r2,[r1]
	cmp r2,#0
	andeq cycles,cycles,#CYC_MASK
	bxeq lr
	mov r2,#0
	strb r2,[r1]
	b waitLine

@ INX/INY/DEX/DEY + BNE only counts: do all the turns that fit in this line at once
delayLoop:
	movs r2,cycles,asr#CYC_SHIFT
	bxle lr
	mov r1,#51
	mul r12,r2,r1				@ turns that fit = cycles / 5
	mov r12,r12,lsr#8
	ldrb r0,[m6502pc]
	cmp r0,#0xC8				@ INY
	beq 1f
	cmp r0,#0xE8				@ INX
	beq 2f
	cmp r0,#0x88				@ DEY
	beq 3f
	cmp r0,#0xCA				@ DEX
	beq 4f
	bx lr
1:	rsb r1,m6502y,#0			@ turns left, in the top byte
	b 5f
2:	rsb r1,m6502x,#0
	b 5f
3:	mov r1,m6502y
	b 5f
4:	mov r1,m6502x
5:	mov r1,r1,lsr#24
	subs r1,r1,#1				@ the last turn runs normally
	bxle lr
	cmp r12,r1
	movlo r1,r12
	add r12,r1,r1,lsl#2
	sub cycles,cycles,r12,lsl#CYC_SHIFT
	cmp r0,#0xC8
	addeq m6502y,m6502y,r1,lsl#24
	cmp r0,#0xE8
	addeq m6502x,m6502x,r1,lsl#24
	cmp r0,#0x88
	subeq m6502y,m6502y,r1,lsl#24
	cmp r0,#0xCA
	subeq m6502x,m6502x,r1,lsl#24
	bx lr

@ ---- $0000-$1FFF: registers, zero page and stack mirrors, RIOT, RAM from $1800 ----
	.global rdLow
	.global wrLow
rdLow:
	cmp addy,#0x1800
	bhs 3f
	tst addy,#0x200
	bne 2f
	tst addy,#0x400
	bne 4f
	and r0,addy,#0xFF
	cmp r0,#0x40
	blo regRead
	and r1,addy,#0x100
	orr r0,r0,r1
	ldrb r0,[m6502zpage,r0]
	bx lr
2:	stmfd sp!,{r2,r3,r12,lr}
	mov r0,addy
	mov r1,cycles
	bl riotRead
	ldmfd sp!,{r2,r3,r12,lr}
	bx lr
3:	ldr r1,=ram-0x1800
	ldrb r0,[r1,addy]
	bx lr
4:	and r1,addy,#0xFF			@ $400: RAM at $480, a sound chip on a few cartridges at $450
	cmp r1,#0x80
	bhs 5f
	sub r1,addy,#0x400
	sub r1,r1,#0x50
	cmp r1,#0x10
	blo pokeyReg
	mov r0,#0
	bx lr
5:	ldr r2,=riotRam-0x80
	ldrb r0,[r2,r1]
	bx lr
wrLow:
	cmp addy,#0x1800
	bhs 3f
	tst addy,#0x200
	bne 2f
	tst addy,#0x400
	bne 4f
	and r1,addy,#0xFF
	cmp r1,#0x40
	blo regWrite
	and r2,addy,#0x100
	orr r1,r1,r2
	strb r0,[m6502zpage,r1]
	bx lr
2:	stmfd sp!,{r0,r1,r2,r3,r12,lr}
	mov r2,cycles
	mov r1,r0
	mov r0,addy
	bl riotWrite
	ldmfd sp!,{r0,r1,r2,r3,r12,lr}
	bx lr
3:	ldr r1,=ram-0x1800
	strb r0,[r1,addy]
	mov r1,#1
	ldr r2,=ramDirty-0x18
	strb r1,[r2,addy,lsr#8]
	bx lr
4:	and r1,addy,#0xFF
	cmp r1,#0x80
	bhs 5f
	sub r1,addy,#0x400
	sub r1,r1,#0x50
	cmp r1,#0x10
	blo wrPokey
	bx lr
5:	ldr r2,=riotRam-0x80
	strb r0,[r2,r1]
	bx lr

@ ---- $2000-$3FFF: RAM and its mirrors ----
	.global rdRam
	.global wrRam
rdRam:
	sub r1,addy,#0x1800
	mov r1,r1,lsl#20
	ldr r2,=ram
	ldrb r0,[r2,r1,lsr#20]
	bx lr
wrRam:
	sub r1,addy,#0x1800
	mov r1,r1,lsl#20
	ldr r2,=ram
	strb r0,[r2,r1,lsr#20]
	orr r1,r1,#1
	ldr r2,=ramDirty
	strb r1,[r2,r1,lsr#28]
	bx lr

@ ---- $4000-$FFFF: cartridge ----
	.global rdCart
	.global wrSgram
	.global wrCart
	.global rdPokey
	.global wrPokey
rdPokey:					@ $4000-$5FFF on a cartridge with the extra sound chip at $4000
	sub r1,addy,#0x4000
	cmp r1,#0x10
	bhs rdCart
pokeyReg:
	stmfd sp!,{r2,r3,r12,lr}
	mov r0,addy
	bl pokeyRead
	ldmfd sp!,{r2,r3,r12,lr}
	bx lr
wrPokey:
	stmfd sp!,{r0,r1,r2,r3,r12,lr}
	mov r1,r0
	mov r0,addy
	bl pokeyWrite
	ldmfd sp!,{r0,r1,r2,r3,r12,lr}
	bx lr
rdCart:						@ host = address + memTbl[address >> 13]
	mov r1,addy,lsr#13
	add r2,m6502ptr,#m6502MemTbl
	ldr r1,[r2,r1,lsl#2]
	ldrb r0,[r1,addy]
	bx lr
wrSgram:
	mov r1,addy,lsr#13
	add r2,m6502ptr,#m6502MemTbl
	ldr r1,[r2,r1,lsl#2]
	strb r0,[r1,addy]
	bx lr
wrCart:						@ a write to ROM space: bank switching
	stmfd sp!,{r0,r1,r2,r3,r12,lr}
	mov r1,r0
	mov r0,addy
	bl cartWrite
	ldmfd sp!,{r0,r1,r2,r3,r12,lr}
	bx lr
	.global copyRow
copyRow:					@ r0 = to, r1 = from, 40 words
	stmfd sp!,{r4-r9}
	.rept 5
	ldmia r1!,{r2-r9}
	stmia r0!,{r2-r9}
	.endr
	ldmfd sp!,{r4-r9}
	bx lr
	.pool
	.end
