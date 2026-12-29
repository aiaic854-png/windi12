# First sector of a USB stick or hard disk, for PCs that start in BIOS mode. The tool that
# writes the disk fills in where the second stage is and leaves the partition table alone.
	.code16
	.globl _start
_start:	cli
	ljmp	$0, $1f
1:	xorw	%ax, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movw	$0x7c00, %sp
	sti
	cld
	movb	%dl, drive
	movb	$0x41, %ah			# can this BIOS read by sector number?
	movw	$0x55aa, %bx
	int	$0x13
	jc	bad
	cmpw	$0xaa55, %bx
	jne	bad

	movl	stage2_lba, %eax
	movl	%eax, dap_lba
	movl	stage2_lba+4, %eax
	movl	%eax, dap_lba+4
	movw	stage2_count, %cx
2:	pushw	%cx
	movb	$0x42, %ah
	movb	drive, %dl
	movw	$dap, %si
	int	$0x13
	jc	bad
	addl	$1, dap_lba
	adcl	$0, dap_lba+4
	addw	$0x20, dap_seg
	popw	%cx
	loop	2b
	movb	drive, %dl
	ljmp	$0, $0x8000

bad:	movw	$msg, %si
3:	lodsb
	testb	%al, %al
	jz	4f
	movb	$0x0e, %ah
	movw	$7, %bx
	int	$0x10
	jmp	3b
4:	hlt
	jmp	4b
msg:	.asciz	"Windi cannot start: the disk could not be read.\r\n"
drive:	.byte	0
	.balign	4
dap:	.byte	16, 0
	.word	1
	.word	0
dap_seg:.word	0x800
dap_lba:.quad	0
	.org	424				# 0x1a8: filled in by the disk tools
stage2_lba:
	.quad	0
stage2_count:
	.word	0
	.org	510
	.word	0xaa55
