#!/bin/bash
# Publish the images under out/ as one GitHub release.
#   scripts/publish-release.sh TAG dev|stable VERSION...
#
# Releases are immutable once published (assets and tag locked, the tag
# name never reusable), so the release is built as a draft: create it,
# upload every asset, check the uploaded digests, then publish. A draft
# has no tag yet, so a failed run leaves nothing behind but the draft,
# which this script deletes. Re-running for a published tag does nothing.
. "$(dirname "$0")/lib.sh"
[ $# -ge 3 ] || die "usage: $0 TAG dev|stable VERSION..."
tag=$1 channel=$2
shift 2
case $channel in dev | stable) ;; *) die "channel must be dev or stable" ;; esac
target=${GITHUB_SHA:-$(git -C "$ROOT" rev-parse HEAD)}

case $(gh release view "$tag" --json isDraft -q .isDraft 2>/dev/null || echo none) in
false) log "$tag is already published"; exit 0 ;;
true) log "deleting the draft left by an earlier run"; gh release delete "$tag" --yes ;;
esac

# stage the assets under unique names, so several Alpine versions fit in
# one release (hard links, no copies)
stage=$OUT/release-$tag
rm -rf "$stage"
mkdir -p "$stage"
trap 'rm -rf "$stage"' EXIT
notes=$stage/.notes.md
if [ "$channel" = dev ]; then
	echo "Development build of $target, not a stable release." > "$notes"
else
	# the CHANGELOG section of this version
	awk -v h="## ${tag#v}" '$0 == h || index($0, h " ") == 1 { on = 1; next } on && /^## / { exit } on' \
		"$ROOT/CHANGELOG.md" > "$notes"
fi
for v; do
	d=$OUT/$v
	img=$d/$IMAGE_NAME-$v-x86.tar.gz
	[ -f "$img" ] && [ -f "$img.sha256" ] || die "no image for $v in $d"
	[ -d "$d/report" ] || [ ! -f "$d/report.tar.gz" ] || tar -xzf "$d/report.tar.gz" -C "$d"
	ln "$img" "$img.sha256" "$stage/"
	ln "$d/manifest" "$stage/$IMAGE_NAME-$v-manifest.txt"
	[ ! -f "$d/report.tar.gz" ] || ln "$d/report.tar.gz" "$stage/$IMAGE_NAME-$v-report.tar.gz"
	for a in "$d"/ish-compat-*.apk; do ln "$a" "$stage/$(basename "$a" .apk)-alpine$v.apk"; done
	{ echo; "$ROOT/scripts/release-notes.sh" "$v"; } >> "$notes"
done

flags=()
[ "$channel" = dev ] && flags+=(--prerelease)
gh release create "$tag" --draft --target "$target" --title "$IMAGE_NAME $tag" \
	--notes-file "$notes" "${flags[@]}"
trap 'rm -rf "$stage"; [ "$(gh release view "$tag" --json isDraft -q .isDraft 2>/dev/null)" = true ] &&
	gh release delete "$tag" --yes' EXIT
gh release upload "$tag" "$stage"/*

# the uploaded bytes must be the ones built: compare GitHub's digests
id=$(gh release view "$tag" --json databaseId -q .databaseId)
n=0
while read -r name digest; do
	[ "$digest" != null ] || die "no digest for $name"
	[ "sha256:$(sha256sum < "$stage/$name" | cut -d' ' -f1)" = "$digest" ] || die "$name: digest differs"
	n=$((n + 1))
done < <(gh api "repos/{owner}/{repo}/releases/$id/assets" --paginate -q '.[] | "\(.name) \(.digest)"')
[ "$n" = "$(ls "$stage" | wc -l)" ] || die "uploaded $n assets, staged $(ls "$stage" | wc -l)"

if [ "$channel" = stable ]; then latest=--latest; else latest=--latest=false; fi
gh release edit "$tag" --draft=false "$latest"
log "published $tag"

if [ "$(gh release view "$tag" --json isImmutable -q .isImmutable)" = true ]; then
	# the attestation can lag the publish by a few seconds
	for i in 1 2 3 4 5 6; do gh release verify "$tag" && break; [ $i != 6 ] || die "no attestation"; sleep 10; done
	for f in "$stage"/*; do gh release verify-asset "$tag" "$f"; done
else
	echo "::warning::$tag is not immutable; enable immutable releases in the repository settings"
fi
