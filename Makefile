CC := clang
LD := ld.lld
AR := ar
NASM := nasm
PYTHON := python3
QEMU := qemu-system-x86_64
QEMU_FLAGS := -M q35 -m 512M -nic user,model=e1000 -serial stdio
OVMF := /usr/share/ovmf/OVMF.fd
FONT := /usr/share/consolefonts/Lat15-Terminus16.psf.gz
LIMINE_BRANCH := v9.x-binary

BUILD := build
ISO := flint.iso

COMMON_FLAGS := -target x86_64-unknown-none-elf -std=gnu17 -O2 -Wall -Wextra -ffreestanding \
	-fno-stack-protector -fno-stack-check -fno-pic -fno-pie -mgeneral-regs-only -mno-red-zone \
	-Iinclude -MMD -MP
KERNEL_CFLAGS := $(COMMON_FLAGS) -mcmodel=kernel -Ilimine
USER_CFLAGS := $(COMMON_FLAGS) -Iuser

COMMON_SOURCES := $(wildcard common/*.c)
KERNEL_SOURCES := $(wildcard kernel/*.c)
USER_LIB_SOURCES := user/lib.c user/terminal.c user/shell.c
PROGRAMS := desktop fetch hello crash web

ASSETS_C := $(BUILD)/assets.c
KERNEL_OBJECTS := $(patsubst %.c,$(BUILD)/kernel/%.o,$(KERNEL_SOURCES) $(COMMON_SOURCES)) \
	$(BUILD)/kernel/assets.o $(BUILD)/kernel/interrupts.o
USER_LIB_OBJECTS := $(patsubst %.c,$(BUILD)/user/%.o,$(USER_LIB_SOURCES) $(COMMON_SOURCES)) $(BUILD)/user/assets.o
PROGRAM_BINARIES := $(addprefix $(BUILD)/rootfs/bin/,$(PROGRAMS))
ROOTFS_FILES := $(wildcard rootfs/*)

.PHONY: all run run-uefi clean distclean

all: $(ISO)

limine/limine.h:
	rm -rf limine
	git clone --depth=1 --branch=$(LIMINE_BRANCH) https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine

$(ASSETS_C): tools/mkassets.py assets/logo.png
	mkdir -p $(dir $@)
	$(PYTHON) tools/mkassets.py $(FONT) assets/logo.png $@

$(BUILD)/kernel/%.o: %.c limine/limine.h
	mkdir -p $(dir $@)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/kernel/assets.o: $(ASSETS_C)
	$(CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/kernel/interrupts.o: kernel/interrupts.asm
	mkdir -p $(dir $@)
	$(NASM) -f elf64 $< -o $@

$(BUILD)/flint.elf: $(KERNEL_OBJECTS) kernel/linker.ld
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T kernel/linker.ld $(KERNEL_OBJECTS) -o $@

$(BUILD)/user/%.o: %.c
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/assets.o: $(ASSETS_C)
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/libflint.a: $(USER_LIB_OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/rootfs/bin/%: $(BUILD)/user/user/%.o $(BUILD)/libflint.a user/linker.ld
	mkdir -p $(dir $@)
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T user/linker.ld $< $(BUILD)/libflint.a -o $@

$(BUILD)/initrd.tar: $(PROGRAM_BINARIES) $(ROOTFS_FILES)
	cp $(ROOTFS_FILES) $(BUILD)/rootfs/
	tar --format=ustar -cf $@ -C $(BUILD)/rootfs .

$(ISO): $(BUILD)/flint.elf $(BUILD)/initrd.tar limine.conf limine/limine.h
	rm -rf $(BUILD)/iso
	mkdir -p $(BUILD)/iso/boot/limine $(BUILD)/iso/EFI/BOOT
	cp $(BUILD)/flint.elf $(BUILD)/initrd.tar $(BUILD)/iso/boot/
	cp limine.conf limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin $(BUILD)/iso/boot/limine/
	cp limine/BOOTX64.EFI $(BUILD)/iso/EFI/BOOT/
	xorriso -as mkisofs -R -r -J -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 \
		-boot-info-table -hfsplus -apm-block-size 2048 --efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label $(BUILD)/iso -o $@ 2>/dev/null
	./limine/limine bios-install $@

run: $(ISO)
	$(QEMU) $(QEMU_FLAGS) -cdrom $(ISO)

run-uefi: $(ISO)
	$(QEMU) $(QEMU_FLAGS) -drive if=pflash,format=raw,readonly=on,file=$(OVMF) -cdrom $(ISO)

clean:
	rm -rf $(BUILD) $(ISO)

distclean: clean
	rm -rf limine

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
