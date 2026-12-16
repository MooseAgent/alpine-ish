#!/bin/bash
# Compare a test run with the baselines and write out/VERSION/report/summary.md.
#   scripts/report.sh VERSION TIER
# Exit status 1 on a unit test failure or a regression.
. "$(dirname "$0")/lib.sh"
version=$1 tier=$2
DEST="$OUT/$version"
REP="$DEST/report"
status=0
grep -q '^FAIL' "$REP/unit.tsv" && status=1
for s in cli py node; do
	"$ROOT/scripts/compare-results.sh" "$REP/$s.tsv" "$ROOT/tests/expected/$s.tsv" > "$REP/$s.compare" || status=1
done
"$ROOT/scripts/gap-report.sh" "$REP"/klog-* > "$REP/gaps.md"
{
	echo "# Test report: $IMAGE_NAME $version, $tier tier"
	echo
	echo "iSH $ISH_COMMIT (Linux CLI build with harness patches)."
	echo
	echo '```'
	cat "$DEST/manifest"
	echo '```'
	echo
	echo "| suite | pass | fail |"
	echo "|---|---|---|"
	for s in unit cli py node; do
		echo "| $s | $(grep -c '^PASS' "$REP/$s.tsv") | $(grep -c '^FAIL' "$REP/$s.tsv") |"
	done
	echo
	echo "## Changes against the baseline"
	echo
	echo '```'
	cat "$REP"/*.compare
	grep '^FAIL' "$REP/unit.tsv" || true
	echo '```'
	echo
	echo "## Kernel log events"
	echo
	cat "$REP/gaps.md"
} > "$REP/summary.md"
exit $status
