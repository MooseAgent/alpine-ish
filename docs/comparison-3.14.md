# Comparison with the iSH default image (Alpine 3.14)

Run on 2026-12-14 with the same iSH build (commit `35bf43d1`, Linux CLI,
harness patches only) and the same tests. The baseline is Alpine 3.14.10
from Alpine's v3.14 repositories, built with `scripts/build-image.sh
--stock 3.14.10`. The iSH app's own default image is Alpine 3.14 from a
dated snapshot of those repositories, so its package versions can be
slightly older than the final 3.14 ones used here.

The generated, test-by-test report is `docs/comparison-3.14-tests.md`
(`scripts/compare-images.sh 3.14.10-stock 3.25.0`).

## Summary

| | stock 3.14.10 | this image, 3.25.0 |
|---|---|---|
| musl | 1.2.2 | 1.2.6 + ish-compat 1.0.0 |
| Python, Node, GCC | 3.9, 14, 10.3 | 3.14, 26, 15.2 |
| unit tests (compat layer checks) | 0 / 9 | 9 / 9 |
| command-line checks passing | 61 of 74 (2 not installable) | 67 of 74 |
| Python checks passing | 26 of 40 (4 not installable) | 34 of 40 |
| Node checks passing | 1 of 12 | 1 of 12 |
| launch sweep, 472 programs present in both | 4 fail that work natively | the same 4 |

The launch sweep (`--version` on every program) does not separate the two
images. On the programs both have, the same four fail in iSH:
npm, npx and node-gyp (segfault) and mtr-packet. Starting a program
rarely reaches the syscalls and instructions that differ; the functional
suites do.

## Tests with different results

Better in 3.25.0 because of iSH compatibility:

| test | stock 3.14 failure |
|---|---|
| threading_timed | `clock_gettime(CLOCK_BOOTTIME)` gives EINVAL (fixed by the layer) |
| fd_passing | `recvmsg` gives EINVAL on an unnamed AF_UNIX peer (fixed by the layer) |
| pandas_core, scipy_core, matplotlib_png | numpy 1.20 refuses to load because iSH's CPUID does not report SSE; numpy in 3.25 loads, and the instructions it then needs are emulated |
| nc listen/connect | `nc: Invalid argument`; cause not isolated (newer netcat or the layer) |
| dig (no server) | hangs after `setsockopt(SO_TIMESTAMP)` fails; cause not isolated (newer BIND or the layer) |
| the 9 unit tests | they test the layer's emulation; stock iSH has none |

Different only because the 3.14 package is older or split differently:
ruby (json is a separate `ruby-json` package in 3.14), rust cargo build
(rustc 1.52 rejects the test program), hyperfine (no `-N` option), yq
(3.14 ships a different yq), sqlalchemy_orm (API change), eza (not
packaged in 3.14). Not installable on 3.14: php84, delta, httpx,
pydantic, click/rich/tabulate set, misc C extensions.

Worse in 3.25.0:

| test | cause |
|---|---|
| gcc varargs codegen, likely also pip_build_c_extension | GCC 15 miscompiles when it runs on iSH; GCC 10 does not. With `ish-patches/upstream/0002` (cmpps, movlhps/movhlps, shufps fixes) GCC 15 compiles the test correctly, so iSH's SSE bugs hit GCC 15's own code |
| sshd + ssh localhost | OpenSSH 10 needs seccomp, which iSH lacks; 3.14 has OpenSSH 8.6. dropbear works on 3.25.0 |
| screen | fails to write its log on 3.25.0; not investigated |
| process_pool_executor | hangs at times on 3.25.0 (passed one of two reruns); Python 3.14 starts workers through forkserver, which needs fd passing that iSH breaks |

Failing on both: procps uptime, ip addr, strace, go build (3.14: crash;
3.25: slow, flaky), multiprocessing fork/default, numpy_core, psutil_info,
and 11 of 12 Node checks (Node 14 prints nothing and exits 0; Node 26
segfaults).

## Notes

- In one of two installs on stock 3.14, git-lfs's post-install script
  crashed with a Go runtime error (`fatal error: wirep: already in go`),
  so `apk add` reported an error. The other install, and both on
  3.25.0, were clean.
- The GCC result is the main regression for anyone compiling on the
  device. It needs the iSH fix; the image cannot work around a
  silently wrong instruction.
