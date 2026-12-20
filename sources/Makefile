CC      := gcc
AS      := as
LD      := ld
AR      := ar
OBJCOPY := objcopy

CFLAGS  := -m32 -ffreestanding -Os -Wall -Wextra -fno-pic -fno-pie \
           -fno-stack-protector -fno-builtin -mno-sse -mno-mmx \
           -fomit-frame-pointer -ffunction-sections -fdata-sections
ASFLAGS := --32
LDFLAGS := -m elf_i386 -z noexecstack --no-warn-rwx-segments

SRCS_C  := kernel.c vga.c kbd.c ata.c fdc.c bf64fs.c bf_vm.c tui.c mbr_data.c rm16_data.c
OBJS_K  := entry.o $(SRCS_C:.c=.o)
PAKS    := $(sort $(wildcard pak/*.pak))
OBJS_P  := $(PAKS:.pak=.o)
PAK_LIB := pak/bf64_paks.a

TOOL_IMG := python3 tools/build_img.py

.PHONY: all clean

all: bf64_pm32.img apps/bf64_edit.img

boot.o: boot.S
	$(AS) $(ASFLAGS) -o $@ $<

boot.bin: boot.o
	$(LD) -m elf_i386 -Ttext=0x7C00 --oformat=binary -o $@ $<

stage2.o: stage2.S
	$(AS) $(ASFLAGS) -o $@ $<

stage2.bin: stage2.o
	$(LD) -m elf_i386 -Ttext=0x7E00 --oformat=binary -o $@ $<

mbr.o: mbr.S
	$(AS) $(ASFLAGS) -o $@ $<

mbr.bin: mbr.o
	$(LD) -m elf_i386 -Ttext=0x7C00 --oformat=binary -o $@ $<

mbr_data.c: mbr.bin tools/build_img.py
	$(TOOL_IMG) c-array mbr.bin g_mbr_template $@ --exact-size 512

rm16_tramp.o: rm16_tramp.S
	$(AS) $(ASFLAGS) -o $@ $<

rm16_tramp.bin: rm16_tramp.o
	$(LD) -m elf_i386 -Ttext=0x6000 --oformat=binary -o $@ $<

rm16_data.c: rm16_tramp.bin tools/build_img.py
	$(TOOL_IMG) c-array rm16_tramp.bin g_rm16_tramp $@ --size-sym g_rm16_tramp_size --max-size 1024

entry.o: entry.S
	$(AS) $(ASFLAGS) -o $@ $<

bf_vm.o: bf_vm.c bf64.h pak/bf64_pak.h pak/pak_abi.h
	$(CC) $(CFLAGS) -O2 -c -o $@ $<

%.o: %.c bf64.h pak/bf64_pak.h pak/pak_abi.h
	$(CC) $(CFLAGS) -c -o $@ $<

pak/%.o: pak/%.pak bf64.h pak/bf64_pak.h pak/pak_abi.h
	$(CC) $(CFLAGS) -x c -c -o $@ $<

$(PAK_LIB): $(OBJS_P)
	$(AR) rcs $@ $(OBJS_P)

kernel.elf: $(OBJS_K) $(PAK_LIB) linker.ld
	$(LD) $(LDFLAGS) --gc-sections -T linker.ld -o $@ --start-group $(OBJS_K) $(PAK_LIB) --end-group

kernel.bin: kernel.elf
	$(OBJCOPY) -O binary $< $@

bf64_pm32.img: boot.bin stage2.bin kernel.bin tools/build_img.py
	$(TOOL_IMG) os-img boot.bin stage2.bin kernel.bin $@

# --- Standalone Dynamic .pak DLL & External 32-bit Text Editor App ---

apps/editstat.o: apps/editstat.pak pak/pak_abi.h apps/editstat_abi.h
	$(CC) $(CFLAGS) -x c -c -o $@ $<

apps/editstat.elf: apps/editstat.o apps/dynpak.ld
	$(LD) $(LDFLAGS) -T apps/dynpak.ld -o $@ $<

apps/editstat.pak.bin: apps/editstat.elf tools/build_img.py
	$(OBJCOPY) -O binary $< $@
	$(TOOL_IMG) patch-pak $< $@ 0x00058000

apps/bf64_edit.o: apps/bf64_edit.c pak/pak_abi.h apps/editstat_abi.h
	$(CC) $(CFLAGS) -c -o $@ $<

apps/bf64_edit.elf: apps/bf64_edit.o apps/app.ld
	$(LD) $(LDFLAGS) -T apps/app.ld -o $@ $<

apps/bf64_edit.bin: apps/bf64_edit.elf
	$(OBJCOPY) -O binary $< $@

apps/bf64_edit.img: apps/bf64_edit.bin apps/editstat.pak.bin tools/build_img.py
	$(TOOL_IMG) app-img apps/bf64_edit.elf apps/bf64_edit.bin "BF64 Text Editor" $@ \
		--load-addr 0x00068000 --pak apps/editstat.pak.bin --pak-lba 64

clean:
	rm -f *.o *.bin *.elf pak/*.o $(PAK_LIB) apps/*.o apps/*.elf apps/*.bin apps/*.img mbr_data.c rm16_data.c bf64_pm32.img
