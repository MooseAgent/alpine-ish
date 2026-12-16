#!/bin/bash
# Compare suite results with the committed baseline.
#   scripts/compare-results.sh RESULT.tsv EXPECTED.tsv
# EXPECTED lines: name<TAB>PASS|FAIL|FLAKY<TAB>optional note
# Exit 1 when a test expected to PASS failed (a regression). Tests that
# now pass but are expected to FAIL, and tests missing from the baseline,
# are reported so the baseline can be updated (scripts/update-baseline.sh).
r=$1 e=$2
awk -F'\t' '
	NR == FNR { if ($0 !~ /^#/ && NF >= 2) base[$1] = $2; next }
	{
		name = $2; got = $1; want = (name in base) ? base[name] : "NEW"
		if (want == "PASS" && got == "FAIL") { printf "REGRESSION  %s (rc %s): %s\n", name, $3, $5; bad++ }
		else if (want == "PASS" && got == "NA") { printf "UNAVAILABLE %s: %s\n", name, $5; bad++ }
		else if (want == "FAIL" && got == "PASS") printf "FIXED       %s\n", name
		else if (want == "NEW") printf "NEW         %s: %s\n", name, got
		else if (want == "FLAKY") printf "FLAKY       %s: %s\n", name, got
	}
	END { exit bad > 0 }
' "$e" "$r"
