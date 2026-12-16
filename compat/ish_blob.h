/* Layout of the header at the start of the code that patch-libc appends
 * to musl's libc (the "blob"). patch-libc fills it in; the blob reads it
 * at run time; --undo uses it to restore the original file exactly.
 * Fields are only ever appended, so a newer patch-libc can undo the
 * patch of an older one. */
#ifndef ISH_BLOB_H
#define ISH_BLOB_H
#include <stdint.h>

#define ISH_BLOB_MAGIC "iSHcompt"
#define ISH_BLOB_VERSION 2

struct ish_blob_hdr {
	char magic[8];
	uint32_t version;
	uint32_t hdr_size;
	/* run time: addresses relative to the blob's load address */
	int32_t entry_rel;        /* musl's original entry point */
	int32_t recvmsg_rel;      /* musl's original recvmsg, 0 if not redirected */
	/* undo information (file offsets and original values) */
	uint32_t orig_size;       /* file size before the blob was appended */
	uint32_t orig_e_entry;
	uint32_t phdr_off;        /* program header that became the blob's PT_LOAD */
	uint32_t orig_phdr[8];
	uint32_t cp_off;          /* where the jump to __ish_cp_ret was written */
	unsigned char orig_cp[8]; /* the 5 bytes it replaced */
	uint32_t sym_off;         /* recvmsg's .dynsym st_value, 0 if untouched */
	uint32_t orig_sym_value;
	char musl_note[32];       /* free text: what was patched */
	/* version 2 and later */
	uint32_t cp_pre_off;      /* where the call to __ish_cp_pre was written */
	unsigned char orig_cp_pre[8]; /* the 8 bytes it replaced */
	uint32_t cgt_sym_off;     /* __clock_gettime64's .dynsym st_value */
	uint32_t orig_cgt_value;
	int32_t cgt_rel;          /* musl's original __clock_gettime64 */
};
#endif
