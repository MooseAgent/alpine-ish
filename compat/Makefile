# Build patch-libc with the compat blob inside it. Runs in an Alpine x86
# container (scripts/build-compat.sh) or on iSH itself.
#   make            patch-libc (static), blob.bin and fix-code (static)
#   make check      relocation and symbol checks on the blob
CC ?= gcc
CFLAGS ?= -O2
# The blob runs before musl has set up TLS: no stack protector, no libc,
# no relocations (all symbols hidden, reached PC-relative or via GOTOFF).
BLOB_CFLAGS = $(CFLAGS) -fPIC -fvisibility=hidden -fno-stack-protector -ffreestanding \
	-fno-asynchronous-unwind-tables -Wall -Wextra -Wno-unused-parameter
BLOB_OBJS = entry.o ish_vsyscall.o ish_traps_s.o ish_compat.o ish_traps.o ish_views.o blob_extra.o

all: patch-libc fix-code

blob.elf: $(BLOB_OBJS) blob.ld
	$(CC) -nostdlib -shared -Wl,-T,blob.ld -Wl,--no-undefined -Wl,--build-id=none -Wl,--no-warn-rwx-segments -o $@ $(BLOB_OBJS) -lgcc
	@if readelf -r $@ | grep -q 'R_386'; then readelf -r $@; echo "blob has relocations"; exit 1; fi

blob.bin: blob.elf
	objcopy -O binary -j .blob $< $@

blob_syms.h: blob.elf
	{ echo '/* generated from blob.elf */'; \
	  nm $< | awk '$$3 == "__ish_entry" { print "#define BLOB_ENTRY 0x" $$1 } \
	               $$3 == "__ish_cp_ret" { print "#define BLOB_CP_RET 0x" $$1 } \
	               $$3 == "__ish_recvmsg" { print "#define BLOB_RECVMSG 0x" $$1 } \
	               $$3 == "__ish_cp_pre" { print "#define BLOB_CP_PRE 0x" $$1 } \
	               $$3 == "__ish_clock_gettime" { print "#define BLOB_CGT 0x" $$1 } \
	               $$3 == "__ish_blob_end" { print "#define BLOB_MEMSZ 0x" $$1 }'; } > $@
	@test $$(grep -c define $@) = 6 || { cat $@; echo "blob symbols missing"; exit 1; }

blob_data.o: blob.bin
	printf '.section .rodata\n.global blob_bin, blob_bin_end\n.balign 16\nblob_bin:\n.incbin "blob.bin"\nblob_bin_end:\n.section .note.GNU-stack,"",@progbits\n' > blob_data.s
	$(CC) -c -o $@ blob_data.s

patch-libc: patch-libc.c ish_blob.h blob_syms.h blob_data.o
	$(CC) $(CFLAGS) -static -Wall -Wextra -o $@ patch-libc.c blob_data.o

fix-code: fix-code.c x86len.h ish_abi.h ish_insn.h
	$(CC) $(CFLAGS) -static -Wall -Wextra -o $@ fix-code.c

entry.o ish_vsyscall.o ish_traps_s.o: %.o: %.s
	$(CC) -c -o $@ $<
ish_compat.o ish_traps.o ish_views.o blob_extra.o: %.o: %.c ish_blob.h
	$(CC) $(BLOB_CFLAGS) -c -o $@ $<

clean:
	rm -f *.o blob.elf blob.bin blob_syms.h blob_data.s patch-libc fix-code
.PHONY: all clean
