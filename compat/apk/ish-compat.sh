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
