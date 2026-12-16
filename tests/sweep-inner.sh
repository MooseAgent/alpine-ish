#!/bin/sh
# Start every program of the given packages once with --version and print
# "path<TAB>exit status". Runs the same way natively and in iSH.
# Busybox applets are skipped (busybox has its own tests) and so are
# programs that act even when given --version.
skip='^(init|reboot|halt|poweroff|shutdown|kill|killall|killall5|pkill|mkfs.*|mke2fs|fsck.*|e2fsck|fdisk|sfdisk|cfdisk|wipefs|swapoff|swapon|mkswap|switch_root|pivot_root|umount|mount|chroot|nologin|login|agetty|getty|sulogin|ctrlaltdel|blkdiscard|hwclock|rtcwake|ldattach|setarch|linux32|linux64|i386|x86_64|nginx|redis-server|lighttpd|sshd|dropbear|yes|tail|cat|tee|sponge|rev|logger)$'
# With --paths, the arguments are programs to start (used for retries).
bb=$(readlink -f /bin/busybox)
list() {
	if [ "$1" = --paths ]; then shift; printf '%s\n' "$@" | sed 's|^/||'
	else for pkg in "$@"; do apk info -qL "$pkg" 2>/dev/null; done; fi
}
list "$@" |
	grep -E '^(usr/)?s?bin/[^/]+$' | sort -u |
	while read -r f; do
		f=/$f
		[ -x "$f" ] && [ -f "$f" ] || continue
		[ "$(readlink -f "$f")" = "$bb" ] && continue
		basename "$f" | grep -qE "$skip" && continue
		timeout -s KILL "${SWEEP_TIMEOUT:-30}" "$f" --version </dev/null >/dev/null 2>&1
		printf '%s\t%s\n' "$f" "$?"
	done
