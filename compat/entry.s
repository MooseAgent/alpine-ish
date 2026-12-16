# Start of the blob that patch-libc appends to musl's libc.so (which is
# also the dynamic loader, /lib/ld-musl-i386.so.1). Its ELF entry point
# is changed to __ish_entry, which runs before any musl code:
#
#   - installs the SIGILL/SIGSEGV emulation (ish_traps.c), raw syscalls only
#   - sets AT_SYSINFO in the auxiliary vector to __ish_vsyscall, so musl
#     installs it as the syscall entry (%gs:16) of every thread
#   - sets AT_SYSINFO_EHDR to 0, so musl does not use iSH's vDSO (whose
#     clock_gettime rejects clocks the syscall fixup can handle)
#
# then jumps to musl's own entry with the stack and registers untouched.

.section .ishhdr,"awx"
.global __ish_hdr
.hidden __ish_hdr
__ish_hdr:
	.space 128              # struct ish_blob_hdr, filled in by patch-libc

.text
.global __ish_entry
.hidden __ish_entry
.type __ish_entry,@function
__ish_entry:
	pushl %edx              # kernel-provided; musl ignores it, keep anyway
	pushl %ebp
	movl %esp,%ebp
	andl $-16,%esp
	call __ish_install_traps
	call 1f
1:	popl %ecx
	addl $_GLOBAL_OFFSET_TABLE_+[.-1b],%ecx
	leal 8(%ebp),%eax       # argc
	movl (%eax),%edx
	leal 8(%eax,%edx,4),%eax  # skip argc, argv[], NULL
2:	cmpl $0,(%eax)          # skip envp[]
	leal 4(%eax),%eax
	jne 2b
3:	movl (%eax),%edx        # auxv: (type, value) pairs up to AT_NULL
	testl %edx,%edx
	jz 5f
	cmpl $32,%edx           # AT_SYSINFO
	jne 4f
	leal __ish_vsyscall@GOTOFF(%ecx),%edx
	movl %edx,4(%eax)
	jmp 6f
4:	cmpl $33,%edx           # AT_SYSINFO_EHDR
	jne 6f
	movl $0,4(%eax)
6:	addl $8,%eax
	jmp 3b
5:	leal __ish_hdr@GOTOFF(%ecx),%eax
	movl 16(%eax),%edx      # entry_rel
	addl %eax,%edx
	movl %ebp,%esp
	popl %ebp
	xchgl %edx,(%esp)       # restore edx, leave the target on the stack
	ret
.size __ish_entry,.-__ish_entry

.section .note.GNU-stack,"",@progbits
