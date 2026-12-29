# Ways into the kernel and back out.
#include "asm.h"

	.section .text.entry, "ax"
	.globl	_start
# From the boot loader: 64-bit mode, boot information in %rdi.
_start:
	cli
	cld
	leaq	boot_stack_top(%rip), %rsp
	xorl	%ebp, %ebp
	pushq	$0
	popfq
	call	kmain
1:	hlt
	jmp	1b

	.text
# ---- system calls: "syscall" leaves the old rip in rcx and rflags in r11 ----
	.globl	syscall_entry
	.balign	16
syscall_entry:
	swapgs
	movq	%rsp, %gs:16
	movq	%gs:8, %rsp
	pushq	$0x2b
	pushq	%gs:16
	pushq	%r11
	pushq	$0x33
	pushq	%rcx
	pushq	$0
	pushq	%rax
	PUSH_REGS
	xorl	%ebp, %ebp
	movq	%rsp, %rdi
	cld
	call	syscall_dispatch
	# interrupts are off and the kernel lock is free from here on
	.globl	leave_to_user
leave_to_user:
	movq	RIP(%rsp), %rcx			# the short way back needs rcx = rip, r11 = rflags
	cmpq	%rcx, RCX(%rsp)
	jne	leave_iret
	movq	RFLAGS(%rsp), %r11
	cmpq	%r11, R11(%rsp)
	jne	leave_iret
	testl	$0x10100, %r11d			# single step or resume flag
	jnz	leave_iret
	shrq	$47, %rcx
	jnz	leave_iret
	cmpq	$0x33, CS(%rsp)
	jne	leave_iret
	POP_REGS
	movq	24+16(%rsp), %rsp		# vec err rip cs rflags [rsp]
	swapgs
	sysretq
leave_iret:
	POP_REGS
	addq	$16, %rsp
	swapgs
	.globl	user_iret
user_iret:
	iretq

# ---- exceptions and interrupts ----
	.altmacro
	.macro	stub vec
	.balign	16
	.if	(\vec == 8) || (\vec >= 10 && \vec <= 14) || (\vec == 17) || (\vec == 21) || (\vec == 29) || (\vec == 30)
	.else
	pushq	$0
	.endif
	pushq	$\vec
	.if	(\vec == 2) || (\vec == 8) || (\vec == 18)
	jmp	paranoid_common
	.else
	jmp	trap_common
	.endif
	.endm

	.globl	trap_stubs
	.balign	16
trap_stubs:
	.set	v, 0
	.rept	256
	stub	%v
	.set	v, v + 1
	.endr

	.noaltmacro
trap_common:
	testb	$3, 24(%rsp)
	jz	1f
	swapgs
	lfence
1:	PUSH_REGS
	cld
	movq	%rsp, %rdi
	call	trap
	testb	$3, CS(%rsp)
	jnz	leave_iret
	POP_REGS
	addq	$16, %rsp
	iretq

# These can arrive at any moment, even before swapgs has run, so look at the real value.
paranoid_common:
	PUSH_REGS
	cld
	xorl	%ebx, %ebx
	movl	$0xc0000101, %ecx
	rdmsr
	testl	%edx, %edx
	js	2f
	swapgs
	incl	%ebx
2:	movq	%rsp, %rdi
	call	trap
	testl	%ebx, %ebx
	jz	3f
	swapgs
3:	POP_REGS
	addq	$16, %rsp
	iretq

# ---- switching threads ----
# void switch_stacks(u64 *save_rsp, u64 new_rsp)
	.globl	switch_stacks
switch_stacks:
	pushq	%rbp
	pushq	%rbx
	pushq	%r12
	pushq	%r13
	pushq	%r14
	pushq	%r15
	movq	%rsp, (%rdi)
	movq	%rsi, %rsp
	popq	%r15
	popq	%r14
	popq	%r13
	popq	%r12
	popq	%rbx
	popq	%rbp
	ret

# first code of a new thread: r12 = function, r13 = argument
	.globl	thread_entry
thread_entry:
	xorl	%ebp, %ebp
	movq	%r12, %rdi
	movq	%r13, %rsi
	call	thread_main
	ud2

# void enter_user(struct regs *r): the way out for new programs and new threads
	.globl	enter_user
enter_user:
	movq	%rdi, %rsp
	jmp	leave_iret

# ---- memory of programs; a fault inside jumps to the address in the table ----
	.globl	stac_patch, clac_patch
# u64 user_copy(void *to, const void *from, u64 n): returns how many bytes were left
	.globl	user_copy
user_copy:
	movq	%rdx, %rcx
	shrq	$3, %rcx
	andl	$7, %edx
stac_patch:
	.byte	0x90, 0x90, 0x90		# stac when the processor has SMAP
3:	rep	movsq
	movl	%edx, %ecx
4:	rep	movsb
clac_patch:
	.byte	0x90, 0x90, 0x90
	xorl	%eax, %eax
	ret
5:	leaq	(%rdx,%rcx,8), %rcx
6:	movq	%rcx, %rax
	jmp	clac_ret
	.globl	clac_ret
clac_ret:
	.byte	0x90, 0x90, 0x90
	ret
	.section .extable, "a"
	.quad	3b, 5b
	.quad	4b, 6b
	.text

# u64 user_clear(void *to, u64 n)
	.globl	user_clear, stac_patch2, clac_patch2
user_clear:
	movq	%rsi, %rcx
	xorl	%eax, %eax
stac_patch2:
	.byte	0x90, 0x90, 0x90
7:	rep	stosb
8:
clac_patch2:
	.byte	0x90, 0x90, 0x90
	movq	%rcx, %rax
	ret
	.section .extable, "a"
	.quad	7b, 8b
	.text

# ---- first code of the other processors: copied to SMP_TRAMPOLINE, starts in real mode ----
	.section .rodata
	.globl	smp_code, smp_code_end, smp_args
	.balign	16
smp_code:
	.code16
	cli
	cld
	xorw	%ax, %ax
	movw	%ax, %ds
	lgdtl	SMP(smp_gdt_desc)
	movl	SMP(smp_cr3), %eax
	movl	%eax, %cr3
	movl	$0x20, %eax
	movl	%eax, %cr4
	movl	$0xc0000080, %ecx
	rdmsr
	orl	$0x900, %eax			# long mode, no-execute
	wrmsr
	movl	$0x80010001, %eax
	movl	%eax, %cr0
	ljmpl	$0x08, $SMP(smp_64)
	.code64
smp_64:	movw	$0x10, %ax
	movw	%ax, %ds
	movw	%ax, %es
	movw	%ax, %ss
	movq	SMP(smp_stack), %rsp
	movl	SMP(smp_id), %edi
	movq	SMP(smp_entry), %rax
	xorl	%ebp, %ebp
	call	*%rax
	.balign	8
smp_gdt: .quad	0, 0x00af9a000000ffff, 0x00cf92000000ffff
smp_gdt_desc:
	.word	23
	.long	SMP(smp_gdt)
	.balign	8
smp_args:
smp_cr3: .quad	0
smp_stack: .quad 0
smp_entry: .quad 0
smp_id:	.quad	0
smp_code_end:

	.bss
	.balign	4096
	.globl	boot_stack_top
	.skip	16384
boot_stack_top:
	.section .note.GNU-stack, "", @progbits
