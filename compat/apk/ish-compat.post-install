#!/bin/sh
# Runs after any apk transaction that changed /lib, e.g. a musl upgrade:
# put the iSH layer back into the new libc. Stock musl keeps working if
# patching is refused (see patch-libc.c), it just lacks the fixes.
/usr/libexec/ish-compat/patch-libc /lib/ld-musl-i386.so.1 || {
	echo "* ish-compat: musl was not patched (see above); programs run without the iSH fixes." >&2
	echo "* ish-compat: please report this with: apk info -v musl ish-compat" >&2
}
exit 0
