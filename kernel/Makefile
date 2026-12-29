# The Windi kernel and its boot loader. "make" builds everything into build/. The live system:
# tools/build-system.sh, the image: tools/mkiso.py, the tests: tools/test.py.
B      := build
CC     := gcc
CFLAGS := -std=gnu11 -O2 -g -ffreestanding -nostdlib -fno-pic -fno-pie -mcmodel=kernel -mno-red-zone -mgeneral-regs-only \
          -fno-omit-frame-pointer -fno-strict-aliasing -fno-asynchronous-unwind-tables -fno-stack-protector -fno-delete-null-pointer-checks \
          -Wall -Wextra -Wno-missing-field-initializers -Wno-dangling-pointer -Wno-type-limits -Wno-array-bounds -Iinclude -MMD -MP
KSRC   := $(wildcard arch/*.c mm/*.c core/*.c fs/*.c drivers/*.c lib/*.c)
KASM   := $(wildcard arch/*.S drivers/*.S)
KOBJ   := $(KSRC:%.c=$B/%.o) $(KASM:%.S=$B/%.S.o)

all: $B/windi.krn $B/cdboot.bin $B/mbr.bin $B/stage2.bin $B/BOOTX64.EFI

$B/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@
$B/%.S.o: %.S
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@
$B/drivers/font.S.o: drivers/font.bin

# linked twice: the second time with the names of all functions for crash reports
LINK = ld -T arch/kernel.ld -z max-page-size=4096 -z noexecstack --no-warn-rwx-segments
$B/windi.krn: $(KOBJ) arch/kernel.ld tools/ksyms.py
	$(LINK) $(KOBJ) -o $B/pass1.elf
	nm $B/pass1.elf | python3 tools/ksyms.py > $B/ksyms.c
	$(CC) $(CFLAGS) -c $B/ksyms.c -o $B/ksyms.o
	$(LINK) $(KOBJ) $B/ksyms.o -o $B/windi.elf
	nm $B/windi.elf | python3 tools/ksyms.py > $B/ksyms2.c
	cmp -s $B/ksyms.c $B/ksyms2.c || { echo "function addresses moved between the two passes"; exit 1; }
	objcopy --strip-all $B/windi.elf $@

BFLAGS := -m32 -march=i686 -mno-sse -mno-mmx -std=gnu11 -Os -ffreestanding -nostdlib -fno-pic -fno-pie -fno-stack-protector -fno-builtin \
          -fno-asynchronous-unwind-tables --param=min-pagesize=0 -Wall -Wextra
BOOT_H := boot/common/loader.h include/bootinfo.h include/types.h
$B/cdboot.bin $B/mbr.bin: $B/%.bin: boot/bios/%.S
	@mkdir -p $B
	$(CC) $(BFLAGS) -c $< -o $B/$*.o
	ld -m elf_i386 -Ttext=0x7c00 -e _start --oformat binary $B/$*.o -o $@
$B/stage2.bin: boot/bios/stage2.S boot/bios/main.c boot/common/loader.c boot/bios/stage2.ld $(BOOT_H)
	@mkdir -p $B/boot
	$(CC) $(BFLAGS) -c boot/bios/stage2.S -o $B/boot/stage2.o
	$(CC) $(BFLAGS) -c boot/bios/main.c -o $B/boot/main.o
	$(CC) $(BFLAGS) -c boot/common/loader.c -o $B/boot/loader.o
	ld -m elf_i386 -T boot/bios/stage2.ld --no-warn-rwx-segments -z noexecstack $B/boot/stage2.o $B/boot/main.o $B/boot/loader.o -o $B/stage2.elf
	objcopy -O binary $B/stage2.elf $@

EFLAGS := -target x86_64-unknown-windows -std=gnu11 -Os -ffreestanding -fshort-wchar -mno-red-zone -mno-sse -mno-mmx -fno-stack-protector -Wall -Wextra
$B/BOOTX64.EFI: boot/uefi/main.c boot/common/loader.c $(BOOT_H)
	@mkdir -p $B/uefi
	clang $(EFLAGS) -c boot/uefi/main.c -o $B/uefi/main.o
	clang $(EFLAGS) -c boot/common/loader.c -o $B/uefi/loader.o
	lld-link /nologo /subsystem:efi_application /entry:efi_main /nodefaultlib /out:$@ $B/uefi/main.o $B/uefi/loader.o

clean:
	rm -rf $B
.PHONY: all clean
-include $(KOBJ:.o=.d)
