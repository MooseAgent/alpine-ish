#!/bin/bash
# Compare the test runs of two images, test by test.
#   scripts/compare-images.sh BASE_LABEL NEW_LABEL > comparison.md
# Both must have been tested (scripts/test.sh, scripts/sweep.sh).
. "$(dirname "$0")/lib.sh"
a=$1 b=$2
A="$OUT/$a/report" B="$OUT/$b/report"
count() { if [ -f "$1" ]; then grep -c "^$2" "$1" || true; else echo -; fi; }
echo "# $a compared with $b"
echo
echo '| | '"$a"' | '"$b"' |'
echo '|---|---|---|'
echo "| musl | $(grep '^musl-' "$OUT/$a/manifest" | head -1) | $(grep '^musl-' "$OUT/$b/manifest" | head -1) |"
echo "| ish-compat | $(sed -n 's/^ish-compat //p' "$OUT/$a/manifest") | $(sed -n 's/^ish-compat //p' "$OUT/$b/manifest") |"
for s in unit cli py node; do
	echo "| $s pass / fail / not installable | $(count "$A/$s.tsv" PASS) / $(count "$A/$s.tsv" FAIL) / $(count "$A/$s.tsv" NA) | $(count "$B/$s.tsv" PASS) / $(count "$B/$s.tsv" FAIL) / $(count "$B/$s.tsv" NA) |"
done
echo "| launch sweep | $(cat "$A/sweep-summary.txt" 2>/dev/null) | $(cat "$B/sweep-summary.txt" 2>/dev/null) |"
# the sweeps cover different program sets (packages differ by branch):
# also compare on the programs both images have
if [ -f "$A/sweep-ish.tsv" ] && [ -f "$B/sweep-ish.tsv" ]; then
	sweep_common() { # REP OTHER: "differs/total" on programs in both
		awk -F'\t' '
			function kind(rc) { return rc == 137 || rc == 124 ? "hang" : rc > 128 && rc < 160 ? "signal" : rc == 0 ? "ok" : "exit" }
			FILENAME == ARGV[1] { other[$1] = 1; next }
			FILENAME == ARGV[2] { nat[$1] = $2; next }
			($1 in other) { t++; n = kind(nat[$1]); i = kind($2); if (n != i && !(n == "exit" && i == "exit")) d++ }
			END { printf "%d of %d", d, t }' "$2/sweep-ish.tsv" "$1/sweep-native.tsv" "$1/sweep-ish.tsv"
	}
	echo "| launch sweep, programs in both images: differ in iSH | $(sweep_common "$A" "$B") | $(sweep_common "$B" "$A") |"
fi
echo
echo "## Tests with different results"
echo
echo "| suite | test | $a | $b |"
echo "|---|---|---|---|"
for s in unit cli py node; do
	[ -f "$A/$s.tsv" ] && [ -f "$B/$s.tsv" ] || continue
	awk -F'\t' -v s="$s" '
		NR == FNR { r[$2] = $1; o[$2] = $5; next }
		{ x = ($2 in r) ? r[$2] : "-"; if (x != $1) printf "| %s | %s | %s | %s |\n", s, $2, x, $1 }
	' "$A/$s.tsv" "$B/$s.tsv"
done
echo
echo "## Failure details for $a"
echo
echo "| test | exit | output tail |"
echo "|---|---|---|"
for s in cli py node; do
	awk -F'\t' '$1 == "FAIL" { o = $5; gsub(/\|/, "/", o); printf "| %s | %s | %s |\n", $2, $3, substr(o, length(o) > 140 ? length(o) - 139 : 1) }' "$A/$s.tsv" 2>/dev/null
done
