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
BEARSSL_TAG := v0.6
STB_COMMIT := 6b5799bae8a1fe3792691ef4b72ae26434c3e799
NANOSVG_COMMIT := 239e102ec2c691f2902e20ace2ed36ee4a35cfe6
LIBWEBP_TAG := v1.5.0
QUICKJS_COMMIT := 6daaa0f12ac4614ffe81376f6f86cc962d4693e7
FIRMWARE_URL := https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain
WIFI_FIRMWARE := iwlwifi-ty-a0-gf-a0-89.ucode iwlwifi-so-a0-gf-a0-89.ucode iwlwifi-ty-a0-gf-a0.pnvm iwlwifi-so-a0-gf-a0.pnvm \
	iwlwifi-8265-36.ucode iwlwifi-8000C-36.ucode iwlwifi-7260-17.ucode iwlwifi-3160-17.ucode iwlwifi-7265-17.ucode \
	iwlwifi-7265D-29.ucode iwlwifi-3168-29.ucode iwlwifi-9260-th-b0-jf-b0-46.ucode iwlwifi-9000-pu-b0-jf-b0-46.ucode \
	iwlwifi-cc-a0-77.ucode iwlwifi-QuZ-a0-hr-b0-77.ucode iwlwifi-Qu-c0-hr-b0-77.ucode iwlwifi-Qu-b0-hr-b0-77.ucode
WIFI_FIRMWARE_FILES := $(addprefix firmware/,$(WIFI_FIRMWARE)) firmware/LICENCE.iwlwifi-firmware
CA_BUNDLE := /etc/ssl/certs/ca-certificates.crt

BUILD := build
ISO := flint.iso

COMMON_FLAGS := -target x86_64-unknown-none-elf -std=gnu17 -O2 -Wall -Wextra -ffreestanding \
	-fno-stack-protector -fno-stack-check -fno-pic -fno-pie -mno-red-zone \
	-Iinclude -MMD -MP
KERNEL_CFLAGS := $(COMMON_FLAGS) -mgeneral-regs-only -mcmodel=kernel -Ilimine
USER_CFLAGS := $(COMMON_FLAGS) -Iuser -Iuser/libc -Ibearssl/inc -Istb -Inanosvg -Ilibwebp/src -isystem quickjs
WEBP_CFLAGS := -target x86_64-unknown-none-elf -std=gnu17 -O2 -w -ffreestanding -fno-stack-protector -fno-pic \
	-fno-pie -mno-red-zone -DNDEBUG -Ilibwebp -Ilibwebp/src -Iuser/libc
QJS_CFLAGS := -target x86_64-unknown-none-elf -std=gnu17 -O2 -w -ffreestanding -fno-stack-protector -fno-pic \
	-fno-pie -mno-red-zone -DNDEBUG -nostdlibinc -Iuser/libc -Iquickjs -DCONFIG_VERSION=\"flint\"
QJS_SOURCES := quickjs dtoa libregexp libunicode cutils
BEARSSL_CFLAGS := -target x86_64-unknown-none-elf -std=gnu17 -O2 -w -ffreestanding -fno-stack-protector \
	-fno-pic -fno-pie -mgeneral-regs-only -mno-red-zone -Iuser/libc -Ibearssl/inc -Ibearssl/src \
	-DBR_USE_URANDOM=0 -DBR_USE_WIN32_RAND=0 -DBR_USE_GETENTROPY=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 \
	-DBR_RDRAND=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_POWER8=0

COMMON_SOURCES := $(wildcard common/*.c)
KERNEL_SOURCES := $(wildcard kernel/*.c)
USER_LIB_SOURCES := user/lib.c user/libc.c user/math.c user/libm.c user/terminal.c user/shell.c user/ui.c user/editor.c
WEB_SOURCES := user/fallback.c user/network.c user/install.c user/jsengine.c user/dom.c user/script.c user/url.c user/tls13.c user/http.c user/html.c user/css.c user/image.c user/accounts.c user/session.c \
	user/settings.c user/wallpaper.c user/clock.c user/update.c user/store.c user/vinbid.c user/fli.c
PROGRAMS := desktop fetch hello crash panic web browser edit view music js appinstall runapp appmaker
WEB_PROGRAMS := web browser desktop view js appinstall runapp appmaker

ASSETS_C := $(BUILD)/assets.c
UI_ASSETS_C := $(BUILD)/ui_assets.c
KERNEL_OBJECTS := $(patsubst %.c,$(BUILD)/kernel/%.o,$(KERNEL_SOURCES) $(COMMON_SOURCES)) \
	$(BUILD)/kernel/assets.o $(BUILD)/kernel/interrupts.o
USER_LIB_OBJECTS := $(patsubst %.c,$(BUILD)/user/%.o,$(USER_LIB_SOURCES) $(COMMON_SOURCES)) $(BUILD)/user/assets.o \
	$(BUILD)/user/ui_assets.o
WEB_OBJECTS := $(patsubst %.c,$(BUILD)/user/%.o,$(WEB_SOURCES)) $(BUILD)/user/trust_anchors.o $(BUILD)/user/unifont.o $(BUILD)/user/prelude.o \
	$(BUILD)/user/stb_image.o $(BUILD)/user/svg.o
PROGRAM_BINARIES := $(addprefix $(BUILD)/rootfs/bin/,$(PROGRAMS))
STORE_APPS := calc snake
STORE_BINARIES := $(addprefix store/,$(addsuffix .app,$(STORE_APPS)))
FLI_APPS := $(patsubst apps/%.txt,$(BUILD)/apps/%.fli,$(wildcard apps/*.txt))
ROOTFS_FILES := $(wildcard rootfs/*)

DEV ?= 1
VERSION := $(shell sed -n 's/.*FLINT_VERSION "\(.*\)".*/\1/p' include/flint/abi.h)
UPDATE := flint-update.tar
LAPTOP := flint-laptop.zip

.PHONY: all run run-uefi clean distclean update laptop fli test test-tls test-fli test-session

all: $(ISO) $(STORE_BINARIES)

update: $(UPDATE)

laptop: $(LAPTOP)

fli: $(FLI_APPS)

test: test-fli test-session
	./tests/run.sh

test-fli:
	./tests/fli.sh

test-session:
	./tests/session.sh

test-tls:
	./tests/tls.sh

limine/limine.h:
	rm -rf limine
	git clone --depth=1 --branch=$(LIMINE_BRANCH) https://github.com/limine-bootloader/limine.git limine
	$(MAKE) -C limine

$(ASSETS_C): tools/mkassets.py assets/logo.png assets/vinbid.png assets/panic.png
	mkdir -p $(dir $@)
	$(PYTHON) tools/mkassets.py $(FONT) assets/logo.png assets/vinbid.png assets/panic.png $@

$(UI_ASSETS_C): tools/mkui.py assets/logo.png assets/vinbid.png $(wildcard assets/dock/*.png) $(wildcard assets/icons/*.png)
	mkdir -p $(dir $@)
	$(PYTHON) tools/mkui.py assets/logo.png assets/vinbid.png assets/icons $@

bearssl/inc/bearssl.h:
	rm -rf bearssl
	git clone https://www.bearssl.org/git/BearSSL bearssl
	git -C bearssl checkout -q $(BEARSSL_TAG)

bearssl/build/brssl: bearssl/inc/bearssl.h
	$(MAKE) -C bearssl build/brssl

stb/stb_image.h:
	mkdir -p stb
	curl -fsSL -o $@ https://raw.githubusercontent.com/nothings/stb/$(STB_COMMIT)/stb_image.h

nanosvg/nanosvg.h:
	mkdir -p nanosvg
	curl -fsSL -o nanosvg/nanosvgrast.h https://raw.githubusercontent.com/memononen/nanosvg/$(NANOSVG_COMMIT)/src/nanosvgrast.h
	curl -fsSL -o $@ https://raw.githubusercontent.com/memononen/nanosvg/$(NANOSVG_COMMIT)/src/nanosvg.h

libwebp/src/webp/decode.h:
	git clone -q --depth 1 --branch $(LIBWEBP_TAG) https://chromium.googlesource.com/webm/libwebp libwebp

quickjs/quickjs.h:
	rm -rf quickjs
	git clone -q https://github.com/bellard/quickjs.git quickjs
	git -c safe.directory='*' -C quickjs checkout -q $(QUICKJS_COMMIT)
	sed -i 's/^#define CONFIG_ATOMICS$$//' quickjs/quickjs.c
	sed -i 's/^    js_atomics_free_waiters(rt);$$/#ifdef CONFIG_ATOMICS\n    js_atomics_free_waiters(rt);\n#endif/' quickjs/quickjs.c

$(BUILD)/libquickjs.a: quickjs/quickjs.h $(wildcard user/libc/*.h user/libc/sys/*.h)
	rm -rf $(BUILD)/quickjs && mkdir -p $(BUILD)/quickjs
	for f in $(QJS_SOURCES); do $(CC) $(QJS_CFLAGS) -c quickjs/$$f.c -o $(BUILD)/quickjs/$$f.o || exit 1; done
	$(AR) rcs $@ $(BUILD)/quickjs/*.o

$(BUILD)/libwebpdec.a: libwebp/src/webp/decode.h
	mkdir -p $(BUILD)/libwebp
	for f in libwebp/src/dec/*.c libwebp/src/dsp/*.c libwebp/src/utils/*.c; do \
		$(CC) $(WEBP_CFLAGS) -c $$f -o $(BUILD)/libwebp/$$(basename $$f .c).o || exit 1; done
	$(AR) rcs $@ $(BUILD)/libwebp/*.o

$(BUILD)/trust_anchors.c: bearssl/build/brssl $(CA_BUNDLE)
	mkdir -p $(dir $@)
	(echo '#include <bearssl.h>'; ./bearssl/build/brssl ta -q $(CA_BUNDLE); \
	 echo 'const br_x509_trust_anchor *const flint_trust_anchors = TAs;'; \
	 echo 'const size_t flint_trust_anchor_count = TAs_NUM;') > $@

$(BUILD)/libbearssl.a: bearssl/inc/bearssl.h
	rm -rf $(BUILD)/bearssl && mkdir -p $(BUILD)/bearssl
	find bearssl/src -name '*.c' | xargs -P 8 -I {} sh -c '$(CC) $(BEARSSL_CFLAGS) -c {} -o $(BUILD)/bearssl/$$(basename {} .c).o'
	$(AR) rcs $@ $(BUILD)/bearssl/*.o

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

$(BUILD)/user/%.o: %.c | bearssl/inc/bearssl.h stb/stb_image.h nanosvg/nanosvg.h libwebp/src/webp/decode.h quickjs/quickjs.h
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/assets.o: $(ASSETS_C)
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/stb_image.o: user/stb_image.c user/stb.h stb/stb_image.h
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -w -c $< -o $@

$(BUILD)/unifont.c: tools/mkunifont.py
	mkdir -p $(BUILD)
	$(PYTHON) tools/mkunifont.py $@

$(BUILD)/user/unifont.o: $(BUILD)/unifont.c
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/ui_assets.o: $(UI_ASSETS_C)
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/svg.o: user/svg.c nanosvg/nanosvg.h
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -w -c $< -o $@

$(BUILD)/prelude.c: user/prelude.js tools/embed.py
	mkdir -p $(dir $@)
	$(PYTHON) tools/embed.py user/prelude.js flint_prelude $@

$(BUILD)/user/prelude.o: $(BUILD)/prelude.c
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(BUILD)/user/trust_anchors.o: $(BUILD)/trust_anchors.c
	mkdir -p $(dir $@)
	$(CC) $(USER_CFLAGS) -w -c $< -o $@

$(BUILD)/libweb.a: $(WEB_OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/libflint.a: $(USER_LIB_OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD)/rootfs/bin/%: $(BUILD)/user/user/%.o $(BUILD)/libflint.a user/linker.ld
	mkdir -p $(dir $@)
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T user/linker.ld $< $(BUILD)/libflint.a -o $@

store/%.app: $(BUILD)/user/user/%.o $(BUILD)/libflint.a user/linker.ld
	mkdir -p $(dir $@)
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T user/linker.ld $< $(BUILD)/libflint.a -o $@

$(BUILD)/apps/%.fli: apps/%.txt store/%.app tools/mkfli.py $(wildcard apps/*.png)
	mkdir -p $(dir $@)
	$(PYTHON) tools/mkfli.py $< store/$*.app $@ $(wildcard apps/$*.png)

$(addprefix $(BUILD)/rootfs/bin/,$(WEB_PROGRAMS)): $(BUILD)/rootfs/bin/%: $(BUILD)/user/user/%.o $(BUILD)/libweb.a \
		$(BUILD)/libbearssl.a $(BUILD)/libwebpdec.a $(BUILD)/libquickjs.a $(BUILD)/libflint.a user/linker.ld
	mkdir -p $(dir $@)
	$(LD) -nostdlib -static -z max-page-size=0x1000 -T user/linker.ld $< $(BUILD)/libweb.a $(BUILD)/libbearssl.a \
		$(BUILD)/libwebpdec.a $(BUILD)/libquickjs.a $(BUILD)/libflint.a -o $@

firmware/LICENCE.iwlwifi-firmware:
	mkdir -p firmware
	curl -fsSL -o $@ $(FIRMWARE_URL)/LICENSES/LICENCE.iwlwifi-firmware

firmware/%:
	mkdir -p firmware
	curl -fsSL -o $@ $(FIRMWARE_URL)/intel/iwlwifi/$*

$(BUILD)/build-kind: FORCE
	@mkdir -p $(BUILD)
	@echo $(if $(filter 1,$(DEV)),development,release) > $@.new
	@cmp -s $@.new $@ || mv $@.new $@
	@rm -f $@.new

FORCE:

$(BUILD)/initrd.tar: $(BUILD)/build-kind $(PROGRAM_BINARIES) $(ROOTFS_FILES) assets/wallpaper-stars.jpg assets/wallpaper-dunes.jpg assets/profile-cat.png $(BUILD)/flint.elf limine.conf LICENSE \
		limine/BOOTX64.EFI tools/laptop/limine.conf \
		$(WIFI_FIRMWARE_FILES)
	cp $(ROOTFS_FILES) $(BUILD)/rootfs/
	mkdir -p $(BUILD)/rootfs/wallpapers $(BUILD)/rootfs/system $(BUILD)/rootfs/system/firmware
	cp $(WIFI_FIRMWARE_FILES) $(BUILD)/rootfs/system/firmware/
	cp assets/wallpaper-stars.jpg $(BUILD)/rootfs/wallpapers/stars.jpg
	cp assets/wallpaper-dunes.jpg $(BUILD)/rootfs/wallpapers/dunes.jpg
	mkdir -p $(BUILD)/rootfs/pictures
	cp assets/profile-cat.png $(BUILD)/rootfs/pictures/flint-cat.png
	cp $(BUILD)/flint.elf $(BUILD)/rootfs/system/kernel.elf
	cp limine.conf $(BUILD)/rootfs/system/limine.conf
	mkdir -p $(BUILD)/rootfs/system/boot
	cp limine/BOOTX64.EFI $(BUILD)/rootfs/system/boot/BOOTX64.EFI
	cp tools/laptop/limine.conf $(BUILD)/rootfs/system/boot/limine.conf
	cp LICENSE $(BUILD)/rootfs/system/license.txt
	cp /usr/share/doc/fonts-unifont/copyright $(BUILD)/rootfs/system/license-unifont.txt
	printf '%s\n' "$(VERSION)" > $(BUILD)/rootfs/system/version.txt
	cp $(BUILD)/build-kind $(BUILD)/rootfs/system/build.txt
	tar --format=ustar -cf $@ -C $(BUILD)/rootfs .

$(LAPTOP): $(BUILD)/flint.elf $(BUILD)/initrd.tar limine/limine.h tools/laptop/install.ps1 tools/laptop/uninstall.ps1 \
		tools/laptop/install.sh tools/laptop/uninstall.sh tools/laptop/limine.conf
	mkdir -p $(BUILD)/flint-laptop
	cp limine/BOOTX64.EFI $(BUILD)/flint.elf $(BUILD)/initrd.tar tools/laptop/install.ps1 tools/laptop/uninstall.ps1 \
		tools/laptop/install.sh tools/laptop/uninstall.sh tools/laptop/limine.conf $(BUILD)/flint-laptop/
	cd $(BUILD) && $(PYTHON) -m zipfile -c ../$@ flint-laptop

$(UPDATE): $(BUILD)/initrd.tar
	tar --format=ustar -cf $@ -C $(BUILD)/rootfs ./bin ./wallpapers ./pictures ./system/version.txt ./system/build.txt ./system/license.txt ./readme.txt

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
	rm -rf limine bearssl stb nanosvg

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
