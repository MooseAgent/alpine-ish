#!/bin/bash
# Build the image for one Alpine release: the official minirootfs,
# upgraded from Alpine's repositories, plus the ish-compat package.
#   scripts/build-image.sh [latest|v3.25|3.25.0]
# Output: out/<version>/{<image>.tar.gz,.sha256,manifest,ish-compat-*.apk}
# Needs Docker. Optional environment: HTTPS_PROXY, EXTRA_CA_CERT.
. "$(dirname "$0")/lib.sh"

# --stock: the comparison baseline, the same rootfs without ish-compat,
# written to out/<version>-stock/ (used for the old iSH default, 3.14)
STOCK=
if [ "${1:-}" = --stock ]; then STOCK=1; shift; fi
NAME=$IMAGE_NAME; [ -z "$STOCK" ] || NAME=alpine-stock
arg=${1:-latest}
case $arg in
[0-9]*.[0-9]*.[0-9]*) VERSION=$arg ;;
*) VERSION=$(branch_version "$(resolve_branch "$arg")") ;;
esac
[ -n "$VERSION" ] || die "cannot resolve Alpine version for '$arg'"
BRANCH="v$(echo "$VERSION" | cut -d. -f1,2)"
DEST="$OUT/$VERSION${STOCK:+-stock}"
log "Alpine $VERSION ($BRANCH) -> $DEST"

TAR=$(fetch_minirootfs "$VERSION")
IMAGE=$(builder_image "$VERSION")
SRC=$(mktemp -d)
trap 'rm -rf "$SRC"' EXIT
cp -r "$ROOT/compat" "$SRC/"
rm -f "$SRC"/compat/*.o "$SRC"/compat/patch-libc "$SRC"/compat/blob.elf "$SRC"/compat/blob.bin "$SRC"/compat/blob_syms.h
cp "$TAR" "$SRC/minirootfs.tar.gz"
cp "$ROOT/scripts/container-build.sh" "$SRC/"
rm -rf "$DEST"
mkdir -p "$DEST"

mapfile -t args < <(docker_args)
docker run "${args[@]}" \
	-e ALPINE_BRANCH="$BRANCH" -e IMAGE_NAME="$NAME" -e STOCK="$STOCK" \
	-e COMPAT_VERSION="$COMPAT_VERSION" -e REPO_SLUG="${REPO_SLUG:-}" \
	-v "$SRC:/src:ro" -v "$DEST:/out" \
	"$IMAGE" linux32 sh ${BUILD_TRACE:+-x} /src/container-build.sh
ls -l "$DEST"
