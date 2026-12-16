# SIGILL entry for the iSH SSE emulation (see ish_traps.c).
# iSH keeps no SSE state in signal frames, so save xmm0-7 before any C
# code can clobber them, let __ish_emu_sse update the saved copy, and
# load it back before returning to the sigreturn trampoline.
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
	sub $8,%esp
	push %eax
	push 16(%ebp)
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
	ret
.size __ish_sigill,.-__ish_sigill

.section .note.GNU-stack,"",@progbits
