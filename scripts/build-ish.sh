#!/bin/bash
# Build iSH's Linux command-line binary at $ISH_COMMIT (a commit, tag or
# branch) with the harness patches, for running tests. Prints the
# directory holding ./ish and ./tools/fakefsify. Needs clang, lld, meson,
# ninja, libarchive and sqlite headers (see MAINTAINING.md).
#   scripts/build-ish.sh
#   ISH_COMMIT=master scripts/build-ish.sh   # newest upstream iSH
. "$(dirname "$0")/lib.sh"
SRC="$CACHE/ish-src"
if [ ! -d "$SRC/.git" ]; then
	git clone -q "$ISH_GIT" "$SRC" >&2
fi
git -C "$SRC" fetch -q origin "$ISH_COMMIT" >&2 || die "cannot fetch $ISH_COMMIT from $ISH_GIT"
sha=$(git -C "$SRC" rev-parse FETCH_HEAD)
BUILD="$CACHE/ish-harness-${sha:0:12}"
if [ -x "$BUILD/ish" ] && [ -x "$BUILD/tools/fakefsify" ]; then
	echo "$BUILD"; exit 0
fi
git -C "$SRC" checkout -q -f "$sha" >&2
git -C "$SRC" clean -qfdx -e build >&2
git -C "$SRC" submodule update -q --init --depth 1 >&2
for p in "$ROOT"/ish-patches/harness/*.patch; do
	git -C "$SRC" apply "$p" >&2 || die "harness patch $(basename "$p") does not apply to iSH ${sha:0:12}"
done
rm -rf "$BUILD"
CC=clang meson setup "$BUILD" "$SRC" >&2
ninja -C "$BUILD" ish tools/fakefsify >&2
git -C "$SRC" checkout -q -f "$sha" >&2
echo "$BUILD"
