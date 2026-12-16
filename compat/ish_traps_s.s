# SIGILL entry for the iSH SSE emulation (see ish_traps.c).
# iSH keeps no SSE state in signal frames, so save xmm0-7 before any C
# code can clobber them, let __ish_emu_sse update the saved copy, and
# load it back before returning (through __ish_sigreturn).
.text
.global __ish_sigill
.hidden __ish_sigill
.type __ish_sigill,@function
__ish_sigill:
	push %ebp
	mov %esp,%ebp
	sub $128,%esp
	and $-16,%esp
	movups %xmm0,0(%esp)
	movups %xmm1,16(%esp)
	movups %xmm2,32(%esp)
	movups %xmm3,48(%esp)
	movups %xmm4,64(%esp)
	movups %xmm5,80(%esp)
	movups %xmm6,96(%esp)
	movups %xmm7,112(%esp)
	mov %esp,%eax
	sub $4,%esp
	push 12(%ebp)           # siginfo
	push %eax               # saved xmm0-7
	push 16(%ebp)           # ucontext
	call __ish_emu_sse
	add $16,%esp
	movups 0(%esp),%xmm0
	movups 16(%esp),%xmm1
	movups 32(%esp),%xmm2
	movups 48(%esp),%xmm3
	movups 64(%esp),%xmm4
	movups 80(%esp),%xmm5
	movups 96(%esp),%xmm6
	movups 112(%esp),%xmm7
	leave
	jmp __ish_sigreturn
.size __ish_sigill,.-__ish_sigill

# SIGSYS entry: iSH builds up to at least 1.3.2 (the App Store version)
# raise SIGSYS for a syscall they lack instead of returning ENOSYS.
.global __ish_sigsys
.hidden __ish_sigsys
.type __ish_sigsys,@function
__ish_sigsys:
	push %ebp
	mov %esp,%ebp
	sub $128,%esp
	and $-16,%esp
	movups %xmm0,0(%esp)
	movups %xmm1,16(%esp)
	movups %xmm2,32(%esp)
	movups %xmm3,48(%esp)
	movups %xmm4,64(%esp)
	movups %xmm5,80(%esp)
	movups %xmm6,96(%esp)
	movups %xmm7,112(%esp)
	mov %esp,%eax
	sub $8,%esp
	push %eax
	push 16(%ebp)
	call __ish_emu_sys
	add $16,%esp
	movups 0(%esp),%xmm0
	movups 16(%esp),%xmm1
	movups 32(%esp),%xmm2
	movups 48(%esp),%xmm3
	movups 64(%esp),%xmm4
	movups 80(%esp),%xmm5
	movups 96(%esp),%xmm6
	movups 112(%esp),%xmm7
	leave
	jmp __ish_sigreturn
.size __ish_sigsys,.-__ish_sigsys

# Return from a handler installed with SA_SIGINFO, at the point where it
# would "ret" to the sigreturn trampoline. iSH's rt_sigreturn restores
# eflags but keeps CF and OF from before the call (it does not re-expand
# its lazy flags), so code interrupted between a compare and its jump
# could branch the wrong way. popfl sets CF and OF properly; the
# rt_sigreturn then leaves them as they are and restores the rest.
# The flags are at uc.uc_mcontext.eflags: 4+4+4+128 (sig, pinfo, puc,
# info) + 20 (uc_flags, uc_link, uc_stack) + 64 into the frame.
.global __ish_sigreturn
.hidden __ish_sigreturn
.type __ish_sigreturn,@function
__ish_sigreturn:
	addl $4,%esp            # the return address, as "ret" would
	pushl 224(%esp)
	popfl
	movl $173,%eax          # rt_sigreturn
	int $128
.size __ish_sigreturn,.-__ish_sigreturn


# Translated instruction: an emulated instruction of 5 or more bytes is
# overwritten, once, with a jump to a per-site stub (see translate_site
# in ish_traps.c), so later executions cost a call instead of a signal:
#   site:  jmp stub; nop...
#   stub:  push $next_ip; push $copy; jmp __ish_xlat_thunk
# where copy holds the original instruction bytes. The thunk builds the
# register array of a signal context, runs the same emulation on the
# copy, writes the registers and flags back and returns to next_ip.
# Entry for fix-code's stubs (K_EMU in fix-code.c). A stub does
#   pushfl; push %eax; movl $ISH_EMU_CALL,%eax; call *%gs:16
#   .byte n; <the instruction, n bytes>
# and __ish_vsyscall jumps here with (%esp) = &n, 4(%esp) = eax and
# 8(%esp) = eflags as the program had them. Make __ish_xlat_thunk's
# frame of them: (%esp) = copy, 4(%esp) = the address after the copy,
# every register and the flags as the program had them.
.global __ish_static_emu
.hidden __ish_static_emu
.type __ish_static_emu,@function
__ish_static_emu:
	xchgl %ecx,(%esp)       # ecx = &n; (%esp) = ecx
	movzbl (%ecx),%eax
	leal 1(%ecx,%eax),%eax  # after the copy
	leal 1(%ecx),%ecx       # the copy
	xchgl %eax,8(%esp)      # 8(%esp) = after the copy; eax = eflags
	pushl %eax
	popfl
	movl 4(%esp),%eax
	movl %ecx,4(%esp)       # 4(%esp) = the copy
	popl %ecx
	jmp __ish_xlat_thunk
.size __ish_static_emu,.-__ish_static_emu

.global __ish_xlat_thunk
.hidden __ish_xlat_thunk
.type __ish_xlat_thunk,@function
__ish_xlat_thunk:
	pushfl
	pushal                  # 0..28(%ebp): edi esi ebp esp ebx edx ecx eax
	movl %esp,%ebp          # 32: eflags, 36: copy, 40: next_ip, 44: caller's esp
	subl $224,%esp
	andl $-16,%esp
	movups %xmm0,0(%esp)
	movups %xmm1,16(%esp)
	movups %xmm2,32(%esp)
	movups %xmm3,48(%esp)
	movups %xmm4,64(%esp)
	movups %xmm5,80(%esp)
	movups %xmm6,96(%esp)
	movups %xmm7,112(%esp)
	leal 128(%esp),%edi     # gregs[]: [4..11] in pushal order
	movl 0(%ebp),%eax
	movl %eax,16(%edi)
	movl 4(%ebp),%eax
	movl %eax,20(%edi)
	movl 8(%ebp),%eax
	movl %eax,24(%edi)
	leal 44(%ebp),%eax
	movl %eax,28(%edi)      # esp as the instruction saw it
	movl 16(%ebp),%eax
	movl %eax,32(%edi)
	movl 20(%ebp),%eax
	movl %eax,36(%edi)
	movl 24(%ebp),%eax
	movl %eax,40(%edi)
	movl 28(%ebp),%eax
	movl %eax,44(%edi)
	movl 36(%ebp),%eax
	movl %eax,56(%edi)      # eip: the copy of the instruction
	movl 32(%ebp),%eax
	movl %eax,64(%edi)      # eflags
	movl %esp,%eax
	subl $8,%esp
	pushl %eax              # xmm array
	pushl %edi              # gregs
	call __ish_xlat_emulate
	addl $16,%esp
	leal 128(%esp),%edi
	movl 16(%edi),%eax
	movl %eax,0(%ebp)
	movl 20(%edi),%eax
	movl %eax,4(%ebp)
	movl 24(%edi),%eax
	movl %eax,8(%ebp)
	movl 32(%edi),%eax
	movl %eax,16(%ebp)
	movl 36(%edi),%eax
	movl %eax,20(%ebp)
	movl 40(%edi),%eax
	movl %eax,24(%ebp)
	movl 44(%edi),%eax
	movl %eax,28(%ebp)
	movl 64(%edi),%eax
	movl %eax,32(%ebp)
	movups 0(%esp),%xmm0
	movups 16(%esp),%xmm1
	movups 32(%esp),%xmm2
	movups 48(%esp),%xmm3
	movups 64(%esp),%xmm4
	movups 80(%esp),%xmm5
	movups 96(%esp),%xmm6
	movups 112(%esp),%xmm7
	movl %ebp,%esp
	popal
	popfl                   # flags as emulated (iSH's sigreturn cannot set CF)
	leal 4(%esp),%esp       # drop copy; lea keeps the flags
	ret                     # to next_ip
.size __ish_xlat_thunk,.-__ish_xlat_thunk

.section .note.GNU-stack,"",@progbits
