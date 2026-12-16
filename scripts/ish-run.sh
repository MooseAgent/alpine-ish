#!/bin/bash
# Run a command inside an iSH filesystem with the CLI build.
#   ISH=<dir from build-ish.sh> scripts/ish-run.sh ROOTFS KLOG cmd [args...]
# KLOG receives iSH's kernel log (missing syscalls, illegal instructions);
# it is capped at 20 MB because a hot SIGILL loop logs millions of lines.
: "${ISH:?set ISH to the output of scripts/build-ish.sh}"
r=$1 klog=$2; shift 2
exec "$ISH/ish" -f "$r" /usr/bin/env \
	PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C.UTF-8 \
	${HTTPS_PROXY:+HTTPS_PROXY=$HTTPS_PROXY https_proxy=$HTTPS_PROXY} \
	"$@" 666> >(head -c 20000000 > "$klog")
