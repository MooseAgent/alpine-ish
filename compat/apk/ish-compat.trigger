#!/bin/sh
# Runs after any apk transaction that changed one of the directories in
# APKBUILD's triggers; apk passes those directories as arguments.
#  - musl changed (/lib): put the iSH layer back into the new libc. Stock
#    musl keeps working if patching is refused (see patch-libc.c), it just
#    lacks the fixes.
#  - binaries changed: rewrite the instructions iSH executes wrongly
#    (fix-code.c), in the files that changed since the last run.
/usr/libexec/ish-compat/patch-libc /lib/ld-musl-i386.so.1 || {
	echo "* ish-compat: musl was not patched (see above); programs run without the iSH fixes." >&2
	echo "* ish-compat: please report this with: apk info -v musl ish-compat" >&2
}
mkdir -p /var/lib/ish-compat
/usr/libexec/ish-compat/fix-code --since /var/lib/ish-compat/fix-code.stamp "$@"
exit 0
