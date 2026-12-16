# shellcheck shell=sh
# ish-compat: warn in login shells when musl's libc lost the iSH layer
# (for example after "apk fix musl").
if [ -x /usr/libexec/ish-compat/patch-libc ] && ! /usr/libexec/ish-compat/patch-libc --check >/dev/null 2>&1; then
	echo "ish-compat: musl lost the iSH layer; run: /usr/libexec/ish-compat/patch-libc" >&2
fi
