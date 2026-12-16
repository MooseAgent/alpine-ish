#!/bin/bash
# Launch sweep: install tests/packages-sweep.txt, start each of their
# programs with --version natively (Docker, i386) and in iSH, and report
# the programs that crash, hang or fail only in iSH.
#   scripts/sweep.sh VERSION
# Output: out/VERSION/report/sweep.md, sweep-native.tsv, sweep-ish.tsv
. "$(dirname "$0")/lib.sh"
label=$1
version=$(label_version "$label")
DEST="$OUT/$label"
IMG=$(label_image "$label")
REP="$DEST/report"
mkdir -p "$REP"
pkgs=$("$ROOT/scripts/resolve-packages.sh" "$version" "$ROOT/tests/packages-sweep.txt" 2> "$REP/sweep-unavailable.txt" | tr '\n' ' ')

log "native run"
mapfile -t args < <(docker_args)
docker import --platform linux/386 "$IMG" "local/$IMAGE_NAME-sweep:$label" >/dev/null
docker run "${args[@]}" -v "$ROOT/tests:/tests:ro" "local/$IMAGE_NAME-sweep:$label" sh -c '
	[ -n "${EXTRA_CA_CERT:-}" ] && cat "$EXTRA_CA_CERT" >> /etc/ssl/certs/ca-certificates.crt
	apk add -q '"$pkgs"' >/dev/null 2>&1 || { apk add '"$pkgs"' >&2; exit 1; }
	sh /tests/sweep-inner.sh '"$pkgs" > "$REP/sweep-native.tsv" || die "native run failed"
docker image rm "local/$IMAGE_NAME-sweep:$label" >/dev/null

log "iSH run"
export ISH
ISH=$("$ROOT/scripts/build-ish.sh")
RFS="$CACHE/rootfs-$label-sweep"
rm -rf "$RFS"
"$ISH/tools/fakefsify" "$IMG" "$RFS"
run() { "$ROOT/scripts/ish-run.sh" "$RFS" "$@"; }
if [ -n "${EXTRA_CA_CERT:-}" ]; then
	run /dev/null /bin/sh -c 'cat >> /etc/ssl/certs/ca-certificates.crt' < "$EXTRA_CA_CERT"
fi
# shellcheck disable=SC2086
timeout 7200 "$ROOT/scripts/ish-run.sh" "$RFS" "$REP/sweep-apk.klog" /sbin/apk add -q $pkgs > "$REP/sweep-apk.log" 2>&1 ||
	log "apk add reported errors in iSH (often a package script that crashed), see $REP/sweep-apk.log"
run /dev/null /bin/sh -c 'cat > /root/sweep-inner.sh' < "$ROOT/tests/sweep-inner.sh"
# shellcheck disable=SC2086
timeout 14400 "$ROOT/scripts/ish-run.sh" "$RFS" "$REP/sweep.klog" /bin/sh /root/sweep-inner.sh $pkgs > "$REP/sweep-ish.tsv" 2>/dev/null || true

# a slow start can hit the 30 s limit when the machine is busy: start the
# programs that timed out once more, one at a time
retry=$(awk -F'\t' '$2 == 137 || $2 == 124 { print $1 }' "$REP/sweep-ish.tsv" | tr '\n' ' ')
if [ -n "$retry" ]; then
	log "retrying: $retry"
	# shellcheck disable=SC2086
	timeout 3600 "$ROOT/scripts/ish-run.sh" "$RFS" /dev/null /usr/bin/env SWEEP_TIMEOUT=120 /bin/sh /root/sweep-inner.sh --paths $retry > "$REP/sweep-retry.tsv" 2>/dev/null || true
	awk -F'\t' 'NR == FNR { r[$1] = $2; next } { if ($1 in r) $2 = r[$1]; print $1 "\t" $2 }' \
		"$REP/sweep-retry.tsv" "$REP/sweep-ish.tsv" > "$REP/sweep-ish.tsv.new" && mv "$REP/sweep-ish.tsv.new" "$REP/sweep-ish.tsv"
fi

"$ROOT/scripts/sweep-report.sh" "$label"
