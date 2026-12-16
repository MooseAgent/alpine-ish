#!/bin/bash
# Print the Alpine versions that need a new image: the newest point release
# of each branch in ALPINE_BRANCHES, unless a GitHub release for it with
# the current COMPAT_VERSION exists already. Uses the gh CLI (CI sets
# GH_TOKEN); with --all, print every version regardless.
#   scripts/check-upstream.sh [--all]
. "$(dirname "$0")/lib.sh"
for b in $ALPINE_BRANCHES; do
	v=$(branch_version "$(resolve_branch "$b")")
	[ -n "$v" ] || die "cannot resolve $b"
	if [ "${1:-}" != --all ] && gh release view "$(release_tag "$v")" >/dev/null 2>&1; then
		log "$v: release $(release_tag "$v") exists"
		continue
	fi
	echo "$v"
done
