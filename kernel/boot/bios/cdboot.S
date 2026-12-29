# First code that runs when a PC in BIOS mode starts from a CD or DVD (El Torito, no
# emulation). The BIOS has loaded these 2048 bytes to 0x7c00. xorriso fills in the "boot
# information table" at offset 8, which says where this file is on the disc. The second
# stage follows directly after these 2048 bytes.
	.code16
	.globl _start
_start:
	jmp	1f
	.org	8
pvd:	.long	0
lba:	.long	0				# start of this file, in 2048-byte sectors
length:	.long	0				# length of this file in bytes
sum:	.long	0
	.org	64
1:	cli
	ljmp	$0, $2f				# some BIOSes start us at 07c0:0000
2:	xorw	%ax, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movw	$0x7c00, %sp
	sti
	cld
	movb	%dl, drive

	movl	lba, %eax
	incl	%eax
	movl	%eax, dap_lba
	movl	length, %ecx
	addl	$2047, %ecx
	shrl	$11, %ecx
	decl	%ecx				# without the first sector
3:	pushl	%ecx				# one sector at a time works on every BIOS
	movb	$0x42, %ah
	movb	drive, %dl
	movw	$dap, %si
	int	$0x13
	jc	bad
	incl	dap_lba
	addw	$0x80, dap_seg
	popl	%ecx
	decl	%ecx
	jnz	3b
	movb	drive, %dl
	ljmp	$0, $0x8000

bad:	movw	$msg, %si
4:	lodsb
	testb	%al, %al
	jz	5f
	movb	$0x0e, %ah
	movw	$7, %bx
	int	$0x10
	jmp	4b
5:	hlt
	jmp	5b
msg:	.asciz	"Windi cannot start: the disc could not be read.\r\n"
drive:	.byte	0
	.balign	4
dap:	.byte	16, 0
	.word	1
	.word	0
dap_seg:.word	0x800
dap_lba:.quad	0
	.org	2048
