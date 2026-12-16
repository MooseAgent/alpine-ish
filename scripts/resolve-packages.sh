#!/bin/bash
# Print the installable names, for an Alpine version, of the packages in
# a list file, applying tests/package-renames.tsv. Names with no package
# on that branch are written to stderr as "unavailable: ...".
#   scripts/resolve-packages.sh VERSION LIST
. "$(dirname "$0")/lib.sh"
version=$1 list=$2
mapfile -t args < <(docker_args)
docker run "${args[@]}" -v "$ROOT/tests:/tests:ro" -v "$(cd "$(dirname "$list")" && pwd)/$(basename "$list"):/list:ro" \
	"$(builder_image "$version")" sh -c '
	[ -n "${EXTRA_CA_CERT:-}" ] && cat "$EXTRA_CA_CERT" >> /etc/ssl/certs/ca-certificates.crt
	b=$(cut -d. -f1,2 /etc/alpine-release)
	printf "https://dl-cdn.alpinelinux.org/alpine/v%s/main\nhttps://dl-cdn.alpinelinux.org/alpine/v%s/community\n" "$b" "$b" > /etc/apk/repositories
	apk update -q >/dev/null
	ok() { apk add -s -q "$1" >/dev/null 2>&1; }
	for p in $(grep -v "^#" /list); do
		if ok "$p"; then echo "$p"; continue; fi
		alt=$(awk -F"\t" -v p="$p" "\$1 == p { print \$2 }" /tests/package-renames.tsv)
		if [ -n "$alt" ] && ok "$alt"; then echo "$alt"; else echo "unavailable: $p" >&2; fi
	done'
