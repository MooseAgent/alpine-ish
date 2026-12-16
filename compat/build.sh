#!/bin/sh
# Build patch-libc inside an Alpine x86 container: build.sh OUTDIR
set -e
apk add -q gcc musl-dev make binutils >/dev/null
rm -rf /tmp/ish-compat-build && cp -r /src /tmp/ish-compat-build && cd /tmp/ish-compat-build
make -s clean all
cp patch-libc fix-code blob.bin "${1:-/src}/"
rm -rf /tmp/ish-compat-build
