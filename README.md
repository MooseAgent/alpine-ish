# Alpine Linux for iSH

A current Alpine Linux x86 root filesystem for [iSH](https://ish.app), with a
compatibility layer for the parts of Linux that iSH does not emulate.
Packages come from Alpine's official repositories. There is no extra
package repository, and `apk upgrade` works as on any Alpine system.

## Install

1. Download `alpine-ish-<version>-x86.tar.gz` from the
   [latest release](https://github.com/MooseAgent/alpine-ish/releases/latest)
   and check it against the `.sha256` file, or with
   `gh release verify-asset <tag> <file>`. Development builds of every
   change are listed as pre-releases on the releases page.
2. In iSH, open Settings, then Filesystems, import the tarball and boot
   from it. This needs an iSH version with filesystem import.
3. Use it like Alpine: `apk update && apk upgrade`, `apk add ...`.

## What is different from stock Alpine

Only one package is added: `ish-compat`. Its apk trigger patches musl's
libc (`/lib/ld-musl-i386.so.1`) on the device, and it patches it again
whenever apk installs a new musl. The patch adds:

- emulation of syscalls and syscall modes that iSH lacks or gets wrong
  (clock_nanosleep, timed and requeue futex operations, close_range,
  faccessat2, timers, timerfd, MADV_DONTNEED, AF_UNIX SOCK_SEQPACKET,
  recvmsg on unnamed AF_UNIX peers, more clocks)
- emulation of CPU instructions iSH lacks: several SSE/SSE2 packed
  float operations, SSE3, SSSE3, the SSE4.1 integer operations and
  popcnt that some Alpine packages use, and x87 fyl2xp1, fprem1, fptan
  and fsincos; rep prefixes that iSH rejects in front of ordinary
  instructions are rewritten
- a fix for iSH dropping a `gs` prefix that comes before an
  operand-size prefix (thread-local storage in Rust programs, Node,
  LLVM)
- code written by JITs (V8 in Node.js) takes effect; iSH would run the
  old translation
- wakeups between processes on shared memory (Python's multiprocessing)
  and fd passing of more than three fds
- network interfaces for `ip addr`, getifaddrs and Node, and the /proc
  files procps and psutil read (/proc/loadavg, /proc/net/dev, statm,
  the cpu line of /proc/stat)
- `ish-strace COMMAND`, a syscall log for programs using musl, since
  strace needs ptrace, which iSH lacks

Programs that do not use musl's shared libc (static binaries, Go
programs) run without the layer. `fix-code` still rewrites the
instructions iSH gets wrong in them, and in Go programs makes syscalls
iSH lacks return ENOSYS instead of killing the program. Login shells
also set `GODEBUG`, `OPENBLAS_CORETYPE` and `OPENSSL_ia32cap` for iSH
(see `/etc/profile.d/ish-compat.sh`).

`/usr/libexec/ish-compat/patch-libc --check` shows whether the layer is
in place. `apk del ish-compat` restores Alpine's libc byte for byte;
binaries `fix-code` rewrote stay rewritten (they run the same on any x86
CPU) until `apk fix` reinstalls them.

## Known limits

The image is tested on the App Store iSH (1.3.2, build 494). Some
failures come from iSH itself and only a new iSH release can fix them.
SSE instructions that iSH computes wrongly without any error (`cmpps`,
`cmppd`, register `movlhps`/`movhlps`, some `shufps` and `shufpd`
masks) are rewritten in installed binaries by `fix-code`, from the apk
trigger; all but about 0.5% of them can be. Go programs need
`GODEBUG=asyncpreemptoff=1`, which login shells set; `go build` still
fails. strace does not run (no ptrace); `ish-strace` covers programs
that use musl. Node.js crashes on upstream iSH master. See
[docs/ish-bugs.md](docs/ish-bugs.md).

Each release lists its test results: unit tests of the layer, about
75 command-line checks, 40 Python checks, and a launch sweep that starts
every program of about 130 common packages in iSH and on real hardware
and reports differences.

## Repository layout

| path | contents |
|---|---|
| `compat/` | the compatibility layer, `patch-libc`, and the apk package |
| `scripts/` | build, test and release scripts |
| `tests/` | unit tests, test suites, baselines, package lists |
| `ish-patches/` | fixes to iSH's Linux build, for the tests only |
| `docs/` | design notes and the list of known iSH bugs |

Maintainers: see [MAINTAINING.md](MAINTAINING.md). A test-by-test
comparison with the iSH default image (Alpine 3.14) is in
[docs/comparison-3.14.md](docs/comparison-3.14.md).

## License

MIT, see [LICENSE](LICENSE). The patches in `ish-patches/` modify iSH,
which is licensed under GPLv3 with the additional terms in its
`LICENSE.IOS`; see [ish-patches/README.md](ish-patches/README.md).
