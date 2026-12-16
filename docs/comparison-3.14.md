# Comparison with the iSH default image (Alpine 3.14)

Run on 2026-12-15 on the iSH build the App Store ships (1.3.2, build
494, commit `216cf98a`, Linux CLI with the harness patches only), with
the same tests for both images. The baseline is Alpine 3.14.10 from
Alpine's v3.14 repositories, built with `scripts/build-image.sh --stock
3.14.10`. The app's own default image is Alpine 3.14 from a dated
snapshot of those repositories, so its package versions can be slightly
older than the final 3.14 ones used here.

The generated, test-by-test report is `docs/comparison-3.14-tests.md`
(`scripts/compare-images.sh 3.14.10-stock 3.25.0`).

## Summary

| | stock 3.14.10 | this image, 3.25.0 |
|---|---|---|
| musl | 1.2.2 | 1.2.6 + ish-compat 1.0.0 |
| Python, Node, GCC | 3.9, 14, 10.3 | 3.14, 26, 15.2 |
| unit tests (compat layer checks) | 0 / 9 | 9 / 9 |
| command-line checks passing | 61 of 76 (3 not installable) | 69 of 76 |
| Python checks passing | 23 of 40 (4 not installable) | 34 of 40 |
| Node checks passing | 8 of 12 | 9 of 12 |
| launch sweep, 472 programs in both: fail in iSH only | 8 | 1 |

In the launch sweep (`--version` on every program), stock 3.14 loses
six man-db programs (man, apropos, whatis, mandb, lexgrog, man-recode)
to SIGSYS: they call seccomp, which build 494 answers by killing the
process. chmem and mtr-packet also fail. On 3.25.0 only mtr-packet
fails; the layer turns the missing syscall into ENOSYS. The other
entries in 3.25.0's sweep report (mc and friends, hugo) exit 1 natively
too, so they are not iSH failures.

## Tests with different results

Better in 3.25.0 because of iSH compatibility:

| test | stock 3.14 failure |
|---|---|
| man | killed by SIGSYS (seccomp) |
| threading_timed | `clock_gettime(CLOCK_BOOTTIME)` gives EINVAL |
| fd_passing | `recvmsg` gives EINVAL on an unnamed AF_UNIX peer |
| pandas_core, scipy_core, matplotlib_png | numpy 1.20 refuses to load because iSH's CPUID does not report SSE; numpy in 3.25 loads, and the instructions it then needs are emulated |
| node http server+fetch | hangs; Node 26 needed the layer's TCP keepalive fix to connect at all |
| nc listen/connect, dig (no server) | `nc: Invalid argument`; dig hangs after `setsockopt(SO_TIMESTAMP)` fails. Cause not isolated (newer packages or the layer) |
| venv_pip_pure | times out on 3.14; not isolated |
| the 9 unit tests | they test the layer's emulation; stock iSH has none |

Different only because the 3.14 package is older or split differently:
ruby (json is a separate `ruby-json` package in 3.14), rust cargo build
(rustc 1.52 rejects the test program), hyperfine (no `-N` option), yq
(3.14 ships a different yq), sqlalchemy_orm (API change), eza (not
packaged in 3.14). Not installable on 3.14: php84, delta, httpx,
pydantic, the click/rich/tabulate set, misc C extensions. The apk musl
smoke test only applies to an image with the layer.

Worse in 3.25.0:

| test | cause |
|---|---|
| gcc varargs codegen, pip_build_c_extension | GCC 15 miscompiles when it runs on iSH; GCC 10 does not. iSH's SSE bugs (cmpps, movlhps/movhlps, shufps) hit GCC 15's own code; a fixed iSH compiles the test correctly |
| sshd + ssh localhost | OpenSSH 10 needs seccomp, which iSH lacks; 3.14 has OpenSSH 8.6. dropbear works on 3.25.0 |
| gh (Go) | timed out in this run; Go programs are slow and flaky on iSH in both images (go build fails on both) |

Failing on both: procps uptime, ip addr, strace, go build,
multiprocessing fork/default, process_pool_executor, numpy_core,
psutil_info, node https fetch (Node 14 has no fetch; on 3.25.0 DNS
times out through the test proxy), npm install and express (V8 aborts
on both Node versions).

## Notes

- The 3.25.0 Python suite ran before the last layer change (TCP
  keepalive options, clock cache); the CLI and Node suites ran after it.
- The GCC result is the main regression for anyone compiling on the
  device. It needs the iSH fix; the image cannot work around a silently
  wrong instruction.
