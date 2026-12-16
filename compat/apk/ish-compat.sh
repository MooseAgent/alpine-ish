# shellcheck shell=sh
# ish-compat: warn in login shells when musl's libc lost the iSH layer
# (for example after "apk fix musl").
if [ -x /usr/libexec/ish-compat/patch-libc ] && ! /usr/libexec/ish-compat/patch-libc --check >/dev/null 2>&1; then
	echo "ish-compat: musl lost the iSH layer; run: /usr/libexec/ish-compat/patch-libc" >&2
fi

# Go: iSH keeps one alternate signal stack per process, not per thread,
# so two threads handling signals at once overwrite each other's frames.
# Go preempts goroutines with a signal (SIGURG) many times a second, which
# makes Go programs (gh, hugo, the go tool) crash or hang at random. With
# asynchronous preemption off, goroutines yield at function calls instead.
case ",${GODEBUG:-}," in
*,asyncpreemptoff=*) ;;
*) export GODEBUG="${GODEBUG:+$GODEBUG,}asyncpreemptoff=1" ;;
esac

# CPU feature choices. iSH reports SSE2 but not SSE, and emulates the
# x87 FPU slowly. OpenBLAS then picks its Pentium III kernels, which do
# double precision on the x87: OPENBLAS_CORETYPE=Northwood (Pentium 4,
# SSE2) makes numpy's dgemm and solve about 10 times faster in iSH.
# OpenSSL's SSE2 code for big-number arithmetic runs slower in iSH than
# its plain integer code: without it a 2048-bit RSA signature (part of
# many TLS handshakes) is about 2.7 times faster.
# Both are ordinary code paths for CPUs without those features.
: "${OPENBLAS_CORETYPE:=Northwood}"
: "${OPENSSL_ia32cap:=~0x4000000}"
export OPENBLAS_CORETYPE OPENSSL_ia32cap
