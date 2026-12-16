#!/bin/bash
# Install packages into an image natively (Docker, i386) and write the
# result as a new tarball, for tests that need many packages: apk inside
# iSH takes 10 to 20 minutes for the full list, natively about one. Package
# scripts and the ish-compat trigger run as in iSH, but natively; the cli
# suite has its own "apk add in iSH" checks for that path.
#   scripts/install-packages.sh IMAGE.tar.gz LIST OUT.tar.gz
# LIST holds one package name per line (scripts/resolve-packages.sh).
# The apk output goes to stderr.
. "$(dirname "$0")/lib.sh"
img=$(cd "$(dirname "$1")" && pwd)/$(basename "$1") list=$2 out=$3
version=$(tar -xzOf "$img" ./etc/alpine-release 2>/dev/null || tar -xzOf "$img" etc/alpine-release)
outdir=$(mkdir -p "$(dirname "$out")" && cd "$(dirname "$out")" && pwd)
mapfile -t args < <(docker_args)
docker run "${args[@]}" -v "$img:/in.tar.gz:ro" -v "$(cd "$(dirname "$list")" && pwd)/$(basename "$list"):/list:ro" \
	-v "$outdir:/out" -e OUT="$(basename "$out")" "$(builder_image "$version")" sh -ec '
	mkdir /r && tar -xzf /in.tar.gz -C /r
	if [ -n "${EXTRA_CA_CERT:-}" ]; then
		cat "$EXTRA_CA_CERT" >> /etc/ssl/certs/ca-certificates.crt
		cp /etc/ssl/certs/ca-certificates.crt /r/etc/ssl/certs/ca-certificates.crt
	fi
	# package scripts run chrooted in /r and expect the basic devices
	for d in "null 1 3" "zero 1 5" "random 1 8" "urandom 1 9"; do set -- $d; mknod -m 666 "/r/dev/$1" c "$2" "$3"; done
	apk --root /r --arch x86 update -q
	apk --root /r --arch x86 add -q $(cat /list) >&2 || echo "apk add reported errors" >&2
	rm -f /r/dev/null /r/dev/zero /r/dev/random /r/dev/urandom
	tar --numeric-owner -czf "/out/$OUT" -C /r .'
