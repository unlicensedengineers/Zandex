@ A GBA ROM of our own for tools/games-port/mgba_check.py: mode 3, the whole
@ screen blue, green while A is held. The header's logo is left zero (mGBA
@ boots without the BIOS check); make-testrom.py fills in the checksum.
	.arm
	.section .text
	.global _start
_start:
	b	main
	.space	156			@ the logo
	.ascii	"ZANDEXTEST  "		@ title
	.ascii	"ZTST"			@ game code
	.ascii	"00"			@ maker
	.byte	0x96, 0, 0
	.space	7
	.byte	0			@ version
	.byte	0			@ header checksum (make-testrom.py)
	.space	2
main:
	mov	r0, #0x04000000
	ldr	r1, =0x0403		@ DISPCNT: mode 3, BG2 on
	strh	r1, [r0]
	ldr	r2, =0x04000130		@ KEYINPUT, a key held reads 0
loop:
	ldrh	r3, [r2]
	tst	r3, #1			@ A
	ldreq	r4, =0x03E003E0		@ green, two pixels
	ldrne	r4, =0x7C007C00		@ blue
	mov	r5, #0x06000000
	ldr	r6, =(240 * 160 / 2)
fill:
	str	r4, [r5], #4
	subs	r6, r6, #1
	bne	fill
	b	loop
	.pool
