# shellcheck shell=bash
# Shared helpers. Source from the repository root: . scripts/lib.sh
set -eu
ROOT=$(cd "$(dirname "${BASH_SOURCE:-$0}")/.." && pwd)
. "$ROOT/config.env"
OUT="${OUT:-$ROOT/out}"
CACHE="${CACHE:-$ROOT/.cache}"

log() { printf '>>> %s\n' "$*" >&2; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

# latest -> v3.25, v3.25 -> v3.25
resolve_branch() {
	case $1 in
	latest) echo "v$(latest_version | cut -d. -f1,2)" ;;
	edge) echo edge ;;
	v*) echo "$1" ;;
	*) echo "v$1" ;;
	esac
}

latest_version() {
	curl -fsSL "$MIRROR/latest-stable/releases/x86/latest-releases.yaml" |
		sed -n 's/^ *version: *//p' | head -n1
}

# newest point release on a branch, e.g. v3.25 -> 3.25.0
branch_version() {
	curl -fsSL "$MIRROR/$1/releases/x86/latest-releases.yaml" |
		sed -n 's/^ *version: *//p' | head -n1
}

# Docker image built from the official minirootfs (no registry pull)
builder_image() {
	local version=$1 tar name="local/alpine-x86:$1"
	if ! docker image inspect "$name" >/dev/null 2>&1; then
		tar=$(fetch_minirootfs "$version")
		docker import --platform linux/386 "$tar" "$name" >/dev/null
	fi
	echo "$name"
}

fetch_minirootfs() {
	local version=$1 branch tar url
	branch="v$(echo "$version" | cut -d. -f1,2)"
	tar="$CACHE/minirootfs-$version-x86.tar.gz"
	url="$MIRROR/$branch/releases/x86/alpine-minirootfs-$version-x86.tar.gz"
	mkdir -p "$CACHE"
	if [ ! -s "$tar" ]; then
		curl -fsSL -o "$tar.part" "$url"
		local want
		want=$(curl -fsSL "$url.sha256" | cut -d' ' -f1)
		echo "$want  $tar.part" | sha256sum -c - >/dev/null || die "checksum mismatch for $url"
		mv "$tar.part" "$tar"
	fi
	echo "$tar"
}

# docker run options shared by all i386 containers
docker_args() {
	printf '%s\n' --rm --platform linux/386 --network host
	if [ -n "${HTTPS_PROXY:-}" ]; then
		printf '%s\n' -e "HTTPS_PROXY=$HTTPS_PROXY" -e "https_proxy=$HTTPS_PROXY"
	fi
	if [ -n "${EXTRA_CA_CERT:-}" ]; then
		printf '%s\n' -v "$EXTRA_CA_CERT:/extra-ca.crt:ro" -e EXTRA_CA_CERT=/extra-ca.crt
	fi
}

# GitHub release tag: vX.Y.Z (COMPAT_VERSION) for stable releases,
# vX.Y.Z-dev-YYYY-MM-DD-SHA7 (UTC date, commit) for development builds
release_tag() {
	case $1 in
	stable) echo "v$COMPAT_VERSION" ;;
	dev) echo "v$COMPAT_VERSION-dev-$(date -u +%F)-$(printf %.7s "${GITHUB_SHA:-$(git -C "$ROOT" rev-parse HEAD)}")" ;;
	*) die "release_tag: dev or stable" ;;
	esac
}

# An output label is an Alpine version, optionally with a suffix for a
# variant image: 3.25.0, or 3.14.10-stock for the stock iSH baseline.
label_version() { echo "${1%%-*}"; }
# the image tarball under out/LABEL
label_image() {
	local f
	f=$(ls "$OUT/$1"/*-x86.tar.gz 2>/dev/null | head -n1)
	[ -n "$f" ] || die "no image in $OUT/$1; run scripts/build-image.sh"
	echo "$f"
}

# Create the device nodes, and /etc/resolv.conf, that the iSH app creates
# at boot (app/AppDelegate.m).
# The Linux command-line build of the App Store iSH (build 494) does not,
# and without them /dev/null becomes a regular file and ptys are missing.
#   ish_prepare_rootfs ROOTFS
ish_prepare_rootfs() {
	"$ROOT/scripts/ish-run.sh" "$1" /dev/null /bin/sh -c '
		set -e
		umask 000
		mkdev() { rm -f "$1"; mknod "$1" c "$2" "$3"; }
		for i in 1 2 3 4 5 6 7; do mkdev /dev/tty$i 4 $i; done
		mkdev /dev/tty 5 0; mkdev /dev/console 5 1; mkdev /dev/ptmx 5 2
		mkdev /dev/null 1 3; mkdev /dev/zero 1 5; mkdev /dev/full 1 7
		mkdev /dev/random 1 8; mkdev /dev/urandom 1 9
		mkdir -p /dev/pts /dev/shm; chmod 1777 /dev/shm' </dev/null
	# the app also writes /etc/resolv.conf from the phone's DNS settings
	if [ -r /etc/resolv.conf ]; then
		"$ROOT/scripts/ish-run.sh" "$1" /dev/null /bin/sh -c 'cat > /etc/resolv.conf' < /etc/resolv.conf
	fi
}
