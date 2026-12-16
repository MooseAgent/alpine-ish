#!/bin/bash
# Write out/VERSION/report/sweep.md from sweep-native.tsv and sweep-ish.tsv.
#   scripts/sweep-report.sh VERSION
. "$(dirname "$0")/lib.sh"
version=$1
REP="$OUT/$version/report"
# exit status: 124/137 hang (killed), >128 other signal, else plain exit code
awk -F'\t' '
	function kind(rc) { return rc == 137 || rc == 124 ? "hang" : rc > 128 && rc < 160 ? "signal " rc - 128 : rc == 0 ? "ok" : "exit " rc }
	NR == FNR { nat[$1] = $2; next }
	{ total++; n = ($1 in nat) ? kind(nat[$1]) : "missing"; i = kind($2)
	  if (n != i && !(n ~ /^exit/ && i ~ /^exit/)) { bad++; printf "| %s | %s | %s |\n", $1, n, i > "/dev/stderr" } }
	END { printf "%d programs started, %d behave differently in iSH\n", total, bad }
' "$REP/sweep-native.tsv" "$REP/sweep-ish.tsv" 2> "$REP/sweep-diff.md" > "$REP/sweep-summary.txt"
mkdir -p "$REP/klog-sweep" && cp "$REP/sweep.klog" "$REP/klog-sweep/1.log" && echo sweep > "$REP/klog-sweep/1.name"
{
	echo "# Launch sweep: $IMAGE_NAME $version"
	echo
	cat "$REP/sweep-summary.txt"
	echo
	echo "| program | native | iSH |"
	echo "|---|---|---|"
	sort "$REP/sweep-diff.md"
	echo
	echo "## Kernel log events"
	echo
	"$ROOT/scripts/gap-report.sh" "$REP/klog-sweep"
} > "$REP/sweep.md"
cat "$REP/sweep-summary.txt"
