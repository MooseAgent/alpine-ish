#!/bin/bash
# Test a built image in iSH.
#   scripts/test.sh smoke|full VERSION
# Uses out/VERSION/<image>.tar.gz. Writes out/VERSION/report/ with results,
# kernel-log gap report and summary.md. Exit status 1 on a unit test
# failure or on a regression against tests/expected/.
. "$(dirname "$0")/lib.sh"
tier=$1 version=$2
DEST="$OUT/$version"
IMG="$DEST/$IMAGE_NAME-$version-x86.tar.gz"
[ -f "$IMG" ] || die "no image at $IMG; run scripts/build-image.sh $version"
REP="$DEST/report"
rm -rf "$REP"
mkdir -p "$REP"
export ISH
ISH=$(SCRIPT_QUIET=1 "$ROOT/scripts/build-ish.sh")

RFS="$CACHE/rootfs-$version-$tier"
rm -rf "$RFS"
"$ISH/tools/fakefsify" "$IMG" "$RFS"
run() { "$ROOT/scripts/ish-run.sh" "$RFS" /dev/null "$@"; }
if [ -n "${EXTRA_CA_CERT:-}" ]; then
	run /bin/sh -c 'cat >> /etc/ssl/certs/ca-certificates.crt' < "$EXTRA_CA_CERT"
fi
log "installing test packages ($tier)"
# shellcheck disable=SC2046
timeout 3600 "$ROOT/scripts/ish-run.sh" "$RFS" "$REP/apk.klog" /sbin/apk add -q \
	$(cat "$ROOT/tests/packages-$tier.txt") > "$REP/apk.log" 2>&1 || die "apk add failed, see $REP/apk.log"
# ca-certificates triggers rewrite the bundle
if [ -n "${EXTRA_CA_CERT:-}" ]; then
	run /bin/sh -c 'cat >> /etc/ssl/certs/ca-certificates.crt' < "$EXTRA_CA_CERT"
fi
run /bin/sh -c 'cat > /root/pytests.py' < "$ROOT/tests/suites/pytests.py"
run /sbin/apk info -v 2>/dev/null | sort > "$REP/packages.txt"

status=0
log "unit tests"
"$ROOT/scripts/test-unit.sh" "$version" "$RFS" "$REP" || status=1
for s in cli py node; do
	log "suite $s ($tier)"
	"$ROOT/scripts/run-suite.sh" "$RFS" "$ROOT/tests/suites/$s.tsv" "$tier" "$REP/$s.tsv" "$REP/klog-$s"
done
"$ROOT/scripts/report.sh" "$version" "$tier" || status=1
log "report: $REP/summary.md"
exit $status
