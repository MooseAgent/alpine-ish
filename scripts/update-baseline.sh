#!/bin/bash
# Update a baseline from a results file. Keeps comments, FLAKY marks and
# notes, and the entries of tests that were not part of this run.
#   scripts/update-baseline.sh RESULT.tsv EXPECTED.tsv
r=$1 e=$2
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
touch "$e"
awk -F'\t' -v OFS='\t' '
	FILENAME == ARGV[1] { got[$2] = $1; order[++n] = $2; next }
	/^#/ { print; next }
	NF >= 2 {
		if ($1 in got) { if ($2 != "FLAKY") $2 = got[$1]; done[$1] = 1 }
		print; next
	}
	END { for (i = 1; i <= n; i++) if (!(order[i] in done)) print order[i], got[order[i]] }
' "$r" "$e" > "$tmp"
cat "$tmp" > "$e"
