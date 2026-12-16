#!/bin/bash
# Summarise iSH kernel-log events from a test run: syscalls iSH lacks,
# unsupported futex ops, illegal instructions and wild page faults, with
# the programs that hit them. Syscalls that compat/ish_compat.c emulates
# are marked "layer": iSH still logs them, but they work. New rows without
# that mark after an Alpine update point at what to emulate next.
#   scripts/gap-report.sh KLOGDIR...
. "$(dirname "$0")/lib.sh"
# syscall numbers with a case in __ish_fix
handled=$(sed -n 's/^#define NR_\([a-z0-9_]*\)[[:space:]]*\([0-9]*\).*/\1 \2/p' "$ROOT/compat/ish_compat.c" |
	while read -r name nr; do grep -q "case NR_$name:" "$ROOT/compat/ish_compat.c" && echo "$nr"; done | tr '\n' ' ')
for d in "$@"; do
	for f in "$d"/*.log; do
		[ -s "$f" ] || continue
		name=$(cat "${f%.log}.name" 2>/dev/null || basename "$f" .log)
		grep -a -E 'missing syscall|stub syscall|FIXME|illegal instruction|page fault' "$f" |
			sed -E -e 's/(illegal instruction) at 0x[0-9a-f]+: (([0-9a-f]{2} ){4}).*/\1 \2/' \
				-e 's/(page fault) on 0x[0-9a-f]+ at 0x[0-9a-f]+/\1/' \
				-e 's/^[0-9]+\(([^)]*)\) (.*)$/\2\t\1/' -e 's/^[0-9]+ //' |
			sort -u | awk -F'\t' -v n="$name" '{ print $1 "\t" ($2 == "" ? n : n " (" $2 ")") }'
	done
done | awk -F'\t' -v handled="$handled" -v names="$ROOT/compat/apk/i386-syscalls.tsv" '
	BEGIN {
		while ((getline l < names) > 0) { split(l, a, "\t"); sc[a[1]] = a[2] }
		split(handled, h, " "); for (i in h) layer[h[i]] = 1
	}
	{ n[$1]++; if (!($1 in ex)) ex[$1] = $2 }
	END {
		for (k in n) {
			note = ""
			if (match(k, /syscall [0-9]+/)) {
				nr = substr(k, RSTART + 8, RLENGTH - 8)
				note = sc[nr] (nr in layer ? ", layer" : "")
			}
			printf "%d\t%s\t%s\t%s\n", n[k], k, note, ex[k]
		}
	}' | sort -t$'\t' -k1,1nr |
	awk -F'\t' 'BEGIN { print "| programs | event | syscall | example |"; print "|---|---|---|---|" }
		{ printf "| %s | %s | %s | %s |\n", $1, $2, $3, $4 }'
