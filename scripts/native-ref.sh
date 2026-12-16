#!/bin/bash
# Compile the unit tests for i386 and record their output on real hardware.
#   scripts/native-ref.sh VERSION DIR
# DIR gets <test>.bin and <test>.native for each tests/unit/*.c.
. "$(dirname "$0")/lib.sh"
version=$1 dir=$2
mkdir -p "$dir"
cp "$ROOT"/tests/unit/*.c "$dir/"
mapfile -t args < <(docker_args)
docker run "${args[@]}" -v "$dir:/w" "$(builder_image "$version")" sh -ec '
	[ -n "${EXTRA_CA_CERT:-}" ] && cat "$EXTRA_CA_CERT" >> /etc/ssl/certs/ca-certificates.crt
	apk add -q gcc musl-dev linux-headers >/dev/null
	cd /w
	for c in *.c; do
		t=${c%.c}
		case $t in sseops|sse3) f=-mssse3 ;; sse41) f="-msse4.1 -mpopcnt" ;; *) f=-msse2 ;; esac
		gcc -O1 $f -o $t.bin $c -lpthread -lm
		./$t.bin > $t.native 2>&1 || true
	done'
ls "$dir"/*.bin >/dev/null
