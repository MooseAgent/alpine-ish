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
	.byte 0x80,0xb8         # cmpb $0,__ish_skip(%eax): the address is
.global __ish_skip_ref1        # written here by __ish_entry
.hidden __ish_skip_ref1
__ish_skip_ref1:
	.long 0
	.byte 0
	jne 5f
3:	pushl %eax              # save nr
	int $128
	cmpl $-4095,%eax
	jae 2f
	addl $4,%esp
	ret
5:	pushl $-4095            # SKIPPED: the real call was not made
	jmp 4f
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

# Entry of musl's cancellable syscalls (__syscall_cp_asm), which use
# int $0x80 directly instead of %gs:16. patch-libc replaced the two loads
# of edi and ebp before that int $0x80 with "call __ish_cp_pre; nop x3".
# A number known to be missing skips the real call (on iSH builds that
# raise SIGSYS for it, that saves a signal per call) and goes straight to
# the fixup in __ish_cp_ret; anything else returns to the int $0x80,
# which stays inside musl's __cp_begin..__cp_end cancellation range.
.global __ish_cp_pre
.hidden __ish_cp_pre
.type __ish_cp_pre,@function
__ish_cp_pre:
	movl 48(%esp),%edi      # 44(%esp) and 48(%esp) in musl's frame
	movl 52(%esp),%ebp
	cmpl $512,%eax
	jae 1f
	.byte 0x80,0xb8         # cmpb $0,__ish_skip(%eax)
.global __ish_skip_ref2
.hidden __ish_skip_ref2
__ish_skip_ref2:
	.long 0
	.byte 0
	jne 2f
1:	ret
2:	addl $4,%esp            # back in musl's frame, as after int $0x80
	movl $-4095,%eax        # SKIPPED
	jmp __ish_cp_ret
.size __ish_cp_pre,.-__ish_cp_pre

# Return path of musl's __syscall_cp_asm. patch-libc replaces the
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
