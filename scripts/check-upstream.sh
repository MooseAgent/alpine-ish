#!/bin/bash
# Print the Alpine versions that need a new image: the newest point release
# of each branch in ALPINE_BRANCHES, unless the newest published release
# (stable or dev) already has an image of it. Uses the gh CLI (CI sets
# GH_TOKEN); with --all, print every version regardless.
#   scripts/check-upstream.sh [--all]
. "$(dirname "$0")/lib.sh"
assets=
if [ "${1:-}" != --all ]; then
	newest=$(gh release list --exclude-drafts --limit 1 --json tagName -q '.[0].tagName')
	[ -z "$newest" ] || assets=$(gh release view "$newest" --json assets -q '.assets[].name')
fi
for b in $ALPINE_BRANCHES; do
	v=$(branch_version "$(resolve_branch "$b")")
	[ -n "$v" ] || die "cannot resolve $b"
	if printf '%s\n' "$assets" | grep -qxF "$IMAGE_NAME-$v-x86.tar.gz"; then
		log "$v: the newest release ($newest) has it"
		continue
	fi
	echo "$v"
done
