# iSH compatibility: syscall entry used through %gs:16 (td->sysinfo).
#
# Calling convention is the kernel's vsyscall one: eax = number,
# ebx, ecx, edx, esi, edi, ebp = args, result in eax, every other
# register preserved.
#
# Fast path: the real syscall, then return. Only a failed call (or a
# number already known to be missing in iSH, see __ish_skip) goes to
# the C fixup __ish_fix(r, nr, a1..a6), which may emulate it.

.text
.global __ish_vsyscall
.hidden __ish_vsyscall
.type __ish_vsyscall,@function
__ish_vsyscall:
	cmpl $512,%eax
	jae 3f
	pushl %ecx
	call 1f
1:	popl %ecx
	addl $_GLOBAL_OFFSET_TABLE_+[.-1b],%ecx
	cmpb $0,__ish_skip@GOTOFF(%ecx,%eax)
	popl %ecx
	je 3f
	pushl $-38              # -ENOSYS, skip the doomed real call
	jmp 4f
3:	pushl %eax              # save nr
	int $128
	cmpl $-4095,%eax
	jae 2f
	addl $4,%esp
	ret
2:	xchgl %eax,(%esp)       # (%esp) = r, eax = nr
4:	pushl %ebx
	pushl %ecx
	pushl %edx
	pushl %esi
	pushl %edi
	pushl %ebp
	pushl %ebp              # args for __ish_fix(r, nr, a1..a6)
	pushl %edi
	pushl %esi
	pushl %edx
	pushl %ecx
	pushl %ebx
	pushl %eax
	pushl 52(%esp)
	call __ish_fix
	addl $32,%esp
	popl %ebp
	popl %edi
	popl %esi
	popl %edx
	popl %ecx
	popl %ebx
	addl $4,%esp
	ret
.size __ish_vsyscall,.-__ish_vsyscall

# long __ish_raw(long nr, long a1, ..., long a6): plain int $0x80.
.global __ish_raw
.hidden __ish_raw
.type __ish_raw,@function
__ish_raw:
	pushl %ebx
	pushl %esi
	pushl %edi
	pushl %ebp
	movl 20(%esp),%eax
	movl 24(%esp),%ebx
	movl 28(%esp),%ecx
	movl 32(%esp),%edx
	movl 36(%esp),%esi
	movl 40(%esp),%edi
	movl 44(%esp),%ebp
	int $128
	popl %ebp
	popl %edi
	popl %esi
	popl %ebx
	ret
.size __ish_raw,.-__ish_raw

# Signal return trampoline for the handlers installed in ish_traps.c.
.global __ish_restore_rt
.hidden __ish_restore_rt
.type __ish_restore_rt,@function
__ish_restore_rt:
	movl $173,%eax          # rt_sigreturn
	int $128
.size __ish_restore_rt,.-__ish_restore_rt

# Return path of musl's __syscall_cp_asm (cancellable syscalls), which
# uses int $0x80 directly instead of %gs:16. preload.c replaces the
# "pop %ebp; pop %edi; pop %esi; pop %ebx; ret" right after that int $0x80
# with a jump here. The syscall arguments are still in ebx..ebp and the
# number is at 24(%esp); a failed call gets the same __ish_fix as the
# %gs:16 path. The int $0x80 itself stays inside musl's
# __cp_begin..__cp_end range, so thread cancellation works as before.
.global __ish_cp_ret
.hidden __ish_cp_ret
.type __ish_cp_ret,@function
__ish_cp_ret:
	cmpl $-4095,%eax
	jae 1f
	popl %ebp
	popl %edi
	popl %esi
	popl %ebx
	ret
1:	pushl %ebp              # args for __ish_fix(r, nr, a1..a6)
	pushl %edi
	pushl %esi
	pushl %edx
	pushl %ecx
	pushl %ebx
	pushl 48(%esp)          # nr: 24(%esp) before the 6 pushes
	pushl %eax
	call __ish_fix
	addl $32,%esp
	popl %ebp
	popl %edi
	popl %esi
	popl %ebx
	ret
.size __ish_cp_ret,.-__ish_cp_ret

.section .note.GNU-stack,"",@progbits
