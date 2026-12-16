#!/bin/bash
# Test a built image in iSH.
#   scripts/test.sh smoke|full VERSION
# Uses out/VERSION/<image>.tar.gz. Writes out/VERSION/report/ with results,
# kernel-log gap report and summary.md. Exit status 1 on a unit test
# failure or on a regression against tests/expected/.
. "$(dirname "$0")/lib.sh"
tier=$1 label=$2
version=$(label_version "$label")
DEST="$OUT/$label"
IMG=$(label_image "$label")
REP="$DEST/report"
# keep the launch sweep results (scripts/sweep.sh) of the same image
mkdir -p "$REP"
find "$REP" -mindepth 1 -maxdepth 1 ! -name 'sweep*' ! -name klog-sweep -exec rm -rf {} +
export ISH
ISH=$(SCRIPT_QUIET=1 "$ROOT/scripts/build-ish.sh")

log "installing test packages ($tier)"
"$ROOT/scripts/resolve-packages.sh" "$version" "$ROOT/tests/packages-$tier.txt" \
	> "$REP/packages-wanted.txt" 2> "$REP/packages-unavailable.txt"
TIMG="$CACHE/testimg-$label-$tier.tar.gz"
"$ROOT/scripts/install-packages.sh" "$IMG" "$REP/packages-wanted.txt" "$TIMG" 2> "$REP/apk.log"

RFS="$CACHE/rootfs-$label-$tier"
rm -rf "$RFS"
"$ISH/tools/fakefsify" "$TIMG" "$RFS"
ish_prepare_rootfs "$RFS"
run() { "$ROOT/scripts/ish-run.sh" "$RFS" /dev/null "$@"; }
if [ -n "${EXTRA_CA_CERT:-}" ]; then
	run /bin/sh -c 'cat >> /etc/ssl/certs/ca-certificates.crt' < "$EXTRA_CA_CERT"
fi
run /bin/sh -c 'cat > /root/pytests.py' < "$ROOT/tests/suites/pytests.py"
run /sbin/apk info -v 2>/dev/null | sort > "$REP/packages.txt"

status=0
log "unit tests"
"$ROOT/scripts/test-unit.sh" "$version" "$RFS" "$REP" || status=1
# The suites run in parallel (TEST_JOBS, default: number of CPUs), each on
# its own copy of the rootfs so they cannot see each other's files.
jobs=${TEST_JOBS:-$(nproc)}
pids=()
for s in cli py node; do
	if [ "${#pids[@]}" -ge "$jobs" ]; then wait "${pids[0]}"; pids=("${pids[@]:1}"); fi
	log "suite $s ($tier)"
	rm -rf "$RFS-$s"
	cp -a "$RFS" "$RFS-$s"
	"$ROOT/scripts/run-suite.sh" "$RFS-$s" "$ROOT/tests/suites/$s.tsv" "$tier" "$REP/$s.tsv" "$REP/klog-$s" 2>/dev/null &
	pids+=($!)
done
wait
rm -rf "$RFS"-cli "$RFS"-py "$RFS"-node
"$ROOT/scripts/report.sh" "$label" "$tier" || status=1
log "report: $REP/summary.md"
exit $status
