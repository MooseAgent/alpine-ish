#!/bin/bash
# Build iSH's Linux command-line binary at $ISH_COMMIT with the harness
# patches, for running tests. Prints the directory holding ./ish and
# ./tools/fakefsify. Needs clang, lld, meson, ninja, libarchive and sqlite
# headers (see MAINTAINING.md).
#   scripts/build-ish.sh [--upstream-fixes]
# --upstream-fixes also applies ish-patches/upstream/ (to check that a fix
# for iSH itself works; never used for the release test).
. "$(dirname "$0")/lib.sh"
variant=harness
[ "${1:-}" = --upstream-fixes ] && variant=fixed
SRC="$CACHE/ish-src"
BUILD="$CACHE/ish-$variant-${ISH_COMMIT:0:12}"
if [ -x "$BUILD/ish" ] && [ -x "$BUILD/tools/fakefsify" ]; then
	echo "$BUILD"; exit 0
fi
if [ ! -d "$SRC/.git" ]; then
	git clone -q "$ISH_GIT" "$SRC" >&2
fi
git -C "$SRC" fetch -q origin "$ISH_COMMIT" >&2 2>/dev/null || true
git -C "$SRC" checkout -q -f "$ISH_COMMIT" >&2
git -C "$SRC" clean -qfdx -e build >&2
git -C "$SRC" submodule update -q --init --depth 1 >&2
for p in "$ROOT"/ish-patches/harness/*.patch; do
	git -C "$SRC" apply "$p" >&2 || die "harness patch $(basename "$p") no longer applies"
done
if [ $variant = fixed ]; then
	for p in "$ROOT"/ish-patches/upstream/*.patch; do
		git -C "$SRC" apply "$p" >&2 || die "upstream patch $(basename "$p") no longer applies"
	done
fi
rm -rf "$BUILD"
CC=clang meson setup "$BUILD" "$SRC" >&2
ninja -C "$BUILD" ish tools/fakefsify >&2
git -C "$SRC" checkout -q -f "$ISH_COMMIT" >&2
echo "$BUILD"
