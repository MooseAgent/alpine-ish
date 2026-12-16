#!/bin/sh
# Runs inside an i386 Alpine container started by scripts/build-image.sh.
#   /src   read-only: compat/, the minirootfs tarball, COMPAT_VERSION
#   /out   output directory for this Alpine version
# Environment: IMAGE_NAME, ALPINE_BRANCH, COMPAT_VERSION, REPO_SLUG, and
# STOCK=1 for the comparison baseline: the same rootfs without ish-compat
set -eu
STOCK=${STOCK:-}
: "${IMAGE_NAME:?}" "${ALPINE_BRANCH:?}" "${COMPAT_VERSION:?}"
OUT=/out
WORK=/work

if [ -n "${EXTRA_CA_CERT:-}" ] && [ -f "$EXTRA_CA_CERT" ]; then
	cat "$EXTRA_CA_CERT" >> /etc/ssl/certs/ca-certificates.crt
fi
apk upgrade -q --no-cache
[ -n "$STOCK" ] || apk add -q --no-cache abuild gcc musl-dev make binutils

# --- 1. the ish-compat package ------------------------------------------
# Built here with a throwaway key: the image installs it from the file,
# there is no package repository to trust.
if [ -z "$STOCK" ]; then
export PACKAGER="ish-alpine <root@localhost>"
abuild-keygen -a -n >/dev/null 2>&1
cp "$HOME"/.config/abuild/*.rsa.pub /etc/apk/keys/
rm -rf "$WORK" && mkdir -p "$WORK/apk"
cp /src/compat/apk/* /src/tests/i386-syscalls.tsv "$WORK/apk/"
mkdir "$WORK/apk/src-compat"
( cd /src/compat && cp Makefile blob.ld ./*.c ./*.h ./*.s "$WORK/apk/src-compat/" )
sed -i "s/@VERSION@/$COMPAT_VERSION/; s|@REPO@|${REPO_SLUG:-}|" "$WORK/apk/APKBUILD"
( cd "$WORK/apk" && REPODEST="$WORK/packages" abuild -F -r >/dev/null )
PKG=$(ls "$WORK"/packages/*/x86/ish-compat-*.apk)
fi

# --- 2. rootfs -------------------------------------------------------------
ROOT="$WORK/rootfs"
mkdir -p "$WORK"
mkdir -p "$ROOT"
tar -xzf /src/minirootfs.tar.gz -C "$ROOT"
# package scripts run chrooted and write to /dev/null; without the node
# they leave a regular file there, which would shadow iSH's own /dev
for d in "null 1 3" "zero 1 5" "random 1 8" "urandom 1 9"; do set -- $d; mknod -m 666 "$ROOT/dev/$1" c "$2" "$3"; done
{
	echo "https://dl-cdn.alpinelinux.org/alpine/$ALPINE_BRANCH/main"
	echo "https://dl-cdn.alpinelinux.org/alpine/$ALPINE_BRANCH/community"
} > "$ROOT/etc/apk/repositories"
apk --root "$ROOT" --arch x86 update -q
apk --root "$ROOT" --arch x86 upgrade -q
mkdir -p "$ROOT/usr/share/ish-compat"
if [ -z "$STOCK" ]; then
	# the post-install script patches the rootfs libc (apk runs it chrooted)
	apk --root "$ROOT" --arch x86 add -q --allow-untrusted "$PKG"
	chroot "$ROOT" /usr/libexec/ish-compat/patch-libc --check
	cp "$PKG" "$ROOT/usr/share/ish-compat/"   # for: apk add --allow-untrusted <it>
fi

# iSH specifics: iSH makes its own device nodes at boot
find "$ROOT/dev" -mindepth 1 -maxdepth 1 -exec rm -rf {} +
mkdir -p "$ROOT/dev/shm" && chmod 1777 "$ROOT/dev/shm"   # POSIX semaphores
rm -rf "$ROOT/ish"   # a /ish dir makes iSH overwrite /etc/apk/repositories on boot
cat > "$ROOT/etc/motd" <<'MOTD'
Alpine Linux for iSH. Packages come from Alpine's own repositories; the
ish-compat package keeps an iSH compatibility layer in musl's libc and
re-applies it whenever apk updates musl. Details: /usr/share/ish-compat/
MOTD

VERSION=$(cat "$ROOT/etc/alpine-release")
DOC="$ROOT/usr/share/ish-compat"
{
	echo "alpine $VERSION"
	if [ -n "$STOCK" ]; then echo "ish-compat none (stock baseline)"; else echo "ish-compat $COMPAT_VERSION"; fi
	echo "built $(date -u +%Y-%m-%dT%H:%M:%SZ)"
} > "$DOC/manifest"
apk --root "$ROOT" --arch x86 info -v 2>/dev/null | sort > "$DOC/packages.txt"
grep -E '^(musl|busybox|apk-tools)-[0-9]' "$DOC/packages.txt" >> "$DOC/manifest"
rm -rf "$ROOT/var/cache/apk/"*

NAME="$IMAGE_NAME-$VERSION-x86"
tar --numeric-owner -czf "$OUT/$NAME.tar.gz" -C "$ROOT" .
( cd "$OUT" && sha256sum "$NAME.tar.gz" > "$NAME.tar.gz.sha256" )
cp "$DOC/manifest" "$OUT/manifest"
[ -n "$STOCK" ] || cp "$PKG" "$OUT/"
echo "built $OUT/$NAME.tar.gz"
