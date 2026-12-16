#!/bin/bash
# Release notes for out/VERSION: manifest, test summary, launch sweep.
. "$(dirname "$0")/lib.sh"
version=$1
DEST="$OUT/$version"
cat <<NOTES
Alpine Linux $version for iSH, with ish-compat $COMPAT_VERSION.

Install: in iSH, Settings > Filesystems > Import, choose
\`$IMAGE_NAME-$version-x86.tar.gz\`, then boot from it. Packages come from
Alpine's own repositories; \`apk upgrade\` is safe (the ish-compat trigger
re-patches musl when it changes).

\`\`\`
$(cat "$DEST/manifest")
\`\`\`

NOTES
[ -f "$DEST/report/summary.md" ] && sed -n '/^| suite/,/^$/p' "$DEST/report/summary.md"
[ -f "$DEST/report/sweep-summary.txt" ] && { echo; echo "Launch sweep: $(cat "$DEST/report/sweep-summary.txt")"; }
echo
echo "Full reports are attached as \`$IMAGE_NAME-$version-report.tar.gz\`."
