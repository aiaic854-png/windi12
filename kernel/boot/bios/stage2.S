# Second stage for BIOS. Starts in 16-bit real mode at 0x8000 with the boot drive in %dl,
# runs the C code in 32-bit protected mode, and goes to 64-bit mode for the kernel.
	.section .text.start, "ax"
	.code16
	.globl	_start
_start:
	cli
	xorw	%ax, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movw	$0x7c00, %sp
	movb	%dl, boot_drive
	movw	$0x2401, %ax			# A20 through the BIOS ...
	int	$0x15
	inb	$0x92, %al			# ... and the chipset, one of them works
	testb	$2, %al
	jnz	1f
	orb	$2, %al
	andb	$0xfe, %al
	outb	%al, $0x92
1:	cli
	lgdtl	gdt_desc
	movl	%cr0, %eax
	orl	$1, %eax
	movl	%eax, %cr0
	ljmpl	$0x08, $pm_start

	.code32
pm_start:
	movw	$0x10, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movw	%ax, %fs
	movw	%ax, %gs
	movl	$0x7800, %esp			# grows down to 0x3000, real mode uses what is below
	cld
	movl	$__bss_start, %edi
	movl	$__bss_end, %ecx
	subl	%edi, %ecx
	xorl	%eax, %eax
	rep	stosb
	call	bios_main
2:	hlt
	jmp	2b

# void bios_call(int number, struct bregs *r): run a BIOS service in real mode
	.globl	bios_call
bios_call:
	pushl	%ebp
	pushl	%ebx
	pushl	%esi
	pushl	%edi
	movl	20(%esp), %eax
	movb	%al, int_number
	movl	24(%esp), %esi			# copy the registers to a place real mode reaches
	movl	$rm_regs, %edi
	movl	$10, %ecx
	rep	movsl
	movl	%esp, saved_esp
	ljmpl	$0x18, $3f
	.code16
3:	movw	$0x20, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movl	%cr0, %eax
	andl	$~1, %eax
	movl	%eax, %cr0
	ljmpw	$0, $4f
4:	xorw	%ax, %ax
	movw	%ax, %ds
	movw	%ax, %ss
	movl	rm_sp, %esp
	lidtl	rm_idt
	movw	rm_regs+32, %es
	movl	rm_regs+0, %eax
	movl	rm_regs+4, %ebx
	movl	rm_regs+8, %ecx
	movl	rm_regs+12, %edx
	movl	rm_regs+16, %esi
	movl	rm_regs+20, %edi
	movl	rm_regs+24, %ebp
	pushl	rm_regs+28
	popw	%ds
	addw	$2, %sp
	sti
	.byte	0xcd
int_number:
	.byte	0
	cli
	pushw	%ds
	pushfl
	pushl	%eax
	xorw	%ax, %ax
	movw	%ax, %ds
	popl	%eax
	popl	rm_regs+36
	popw	rm_regs+28
	movl	%eax, rm_regs+0
	movl	%ebx, rm_regs+4
	movl	%ecx, rm_regs+8
	movl	%edx, rm_regs+12
	movl	%esi, rm_regs+16
	movl	%edi, rm_regs+20
	movl	%ebp, rm_regs+24
	movw	%es, rm_regs+32
	lgdtl	gdt_desc
	movl	%cr0, %eax
	orl	$1, %eax
	movl	%eax, %cr0
	ljmpl	$0x08, $5f
	.code32
5:	movw	$0x10, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movl	saved_esp, %esp
	cld
	movl	24(%esp), %edi
	movl	$rm_regs, %esi
	movl	$10, %ecx
	rep	movsl
	popl	%edi
	popl	%esi
	popl	%ebx
	popl	%ebp
	ret

# void start_kernel(u32 cr3, u32 entry_low, u32 entry_high, u32 boot_info)
	.globl	start_kernel
start_kernel:
	movl	4(%esp), %eax
	movl	%eax, %cr3
	movl	%cr4, %eax
	orl	$0x20, %eax			# PAE
	movl	%eax, %cr4
	movl	$0xc0000080, %ecx
	rdmsr
	orl	$0x100, %eax			# long mode
	wrmsr
	movl	8(%esp), %esi
	movl	12(%esp), %edi
	movl	16(%esp), %ebx
	movl	%cr0, %eax
	orl	$0x80000001, %eax
	movl	%eax, %cr0
	ljmpl	$0x28, $6f
	.code64
6:	movw	$0x10, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	shlq	$32, %rdi
	movl	%esi, %eax
	orq	%rdi, %rax
	movl	%ebx, %edi			# boot information, at its PHYS_BASE address
	movabsq	$0xffff800000000000, %rcx
	addq	%rcx, %rdi
	jmp	*%rax

	.balign	8
gdt:	.quad	0
	.quad	0x00cf9a000000ffff		# 08 code 32
	.quad	0x00cf92000000ffff		# 10 data
	.quad	0x00009a000000ffff		# 18 code 16
	.quad	0x000092000000ffff		# 20 data 16
	.quad	0x00af9a000000ffff		# 28 code 64
gdt_desc:
	.word	. - gdt - 1
	.long	gdt
rm_idt:	.word	0x3ff
	.long	0
	.balign	4
saved_esp: .long 0
rm_sp:	.long	0x3000
rm_regs: .fill	10, 4, 0
	.globl	boot_drive
boot_drive: .long 0
