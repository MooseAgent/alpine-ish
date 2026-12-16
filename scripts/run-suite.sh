#!/bin/bash
# Run one test suite inside an iSH filesystem, one fresh iSH instance per
# test so a hang or crash cannot stall the rest.
#   ISH=... scripts/run-suite.sh ROOTFS SUITE.tsv TIER RESULT.tsv KLOGDIR
# SUITE lines: name<TAB>tier<TAB>expected-output-substring<TAB>command
# tier is "smoke" or "full"; TIER=full runs both. Output goes through a
# pipe inside iSH: the Linux build passes the host's stdout straight
# through, and some programs (Node's console.log) write nothing to it. Each test starts in an
# empty /root/t. RESULT lines: PASS|FAIL|NA<TAB>name<TAB>rc<TAB>seconds<TAB>output tail
. "$(dirname "$0")/lib.sh"
set +e   # a test that kills iSH must not stop the suite
r=$1 suite=$2 tier=$3 result=$4 kdir=$5
TIMEOUT=${TEST_TIMEOUT:-300}
mkdir -p "$kdir"
: > "$result"
n=0
while IFS= read -r line; do
	[[ -z $line || $line == \#* ]] && continue
	name=$(cut -f1 <<<"$line"); t=$(cut -f2 <<<"$line"); want=$(cut -f3 <<<"$line"); cmd=$(cut -f4- <<<"$line")
	[[ $tier = smoke && $t != smoke ]] && continue
	n=$((n + 1))
	t0=$(date +%s)
	out=$(timeout -k 5 "$TIMEOUT" "$ROOT/scripts/ish-run.sh" "$r" "$kdir/$n.log" /bin/sh -c \
		"rm -rf /root/t; mkdir -p /root/t && cd /root/t && { sh -lc \"\$1\"; printf '\n__RC=%s\n' \$?; } 2>&1 | cat" _ "$cmd" 2>&1 </dev/null)
	hrc=$?
	t1=$(date +%s)
	echo "$name" > "$kdir/$n.name"
	rc=$(sed -n 's/^__RC=//p' <<<"$out" | tail -n1)
	[[ -z $rc ]] && rc="T$hrc"   # no marker: iSH itself was killed or crashed
	out=$(grep -v -e 'timeout: warning' -e '^__RC=' <<<"$out")
	res=PASS
	[[ $rc != 0 ]] && res=FAIL
	[[ -n $want ]] && ! grep -qF -- "$want" <<<"$out" && res=FAIL
	# NA: the program or Python module is not installed (older images
	# lack some packages; see scripts/resolve-packages.sh)
	if [[ $res = FAIL ]] && { [[ $rc = 127 ]] || grep -qE "ModuleNotFoundError|No module named" <<<"$out"; }; then
		res=NA
	fi
	printf '%s\t%s\t%s\t%s\t%s\n' "$res" "$name" "$rc" "$((t1 - t0))" \
		"$(printf %s "$out" | tr '\n\t' '  ' | tail -c 200)" | tee -a "$result" | cut -c1-120 >&2
done < "$suite"
