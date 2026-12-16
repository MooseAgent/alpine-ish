#!/bin/bash
# Run the unit tests inside an iSH filesystem and compare with native runs.
#   ISH=... scripts/test-unit.sh VERSION ROOTFS REPORTDIR
. "$(dirname "$0")/lib.sh"
version=$1 r=$2 rep=$3
nat="$rep/unit"
# UNIT_RECHECK=1: only re-evaluate the outputs of an earlier run
[ -n "${UNIT_RECHECK:-}" ] || "$ROOT/scripts/native-ref.sh" "$version" "$nat"

for bin in "$nat"/*.bin; do
	t=$(basename "$bin" .bin)
	[ -n "${UNIT_RECHECK:-}" ] || {
	# fix-code runs on it as the apk trigger does on installed binaries
	"$ROOT/scripts/ish-run.sh" "$r" /dev/null /bin/sh -c "cat > /root/$t; chmod +x /root/$t; [ ! -x /usr/libexec/ish-compat/fix-code ] || /usr/libexec/ish-compat/fix-code /root/$t" < "$bin"
	# not as pid 1: when pid 1 exits, iSH kills the remaining threads
	timeout 300 "$ROOT/scripts/ish-run.sh" "$r" "$nat/$t.klog" /bin/sh -c "/root/$t" > "$nat/$t.ish" 2>&1 || true
	}
	case $t in
	ishtest)
		# self-checking; the native run must pass too
		if grep -q '^0 failure' "$nat/$t.ish"; then echo "PASS	unit/$t"
		else echo "FAIL	unit/$t	$(grep FAIL "$nat/$t.ish" | head -3 | tr '\n' ' ')"; fi ;;
	*)
		# lines that differ on either side; a crash shows as missing lines
		bad=$(diff "$nat/$t.native" "$nat/$t.ish" | sed -n 's/^[<>] //p' |
			awk 'NR == FNR { if ($0 !~ /^#/) ok[$1] = 1; next } !($1 in ok)' \
				"$ROOT/tests/unit/allowed-diffs.txt" - )
		if [ -z "$bad" ]; then echo "PASS	unit/$t"
		else echo "FAIL	unit/$t	$(head -3 <<<"$bad" | tr '\n' ' ')"; fi ;;
	esac
done | tee "$rep/unit.tsv"
! grep -q '^FAIL' "$rep/unit.tsv"
