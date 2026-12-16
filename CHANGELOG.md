# Changelog

Versions of the project (`COMPAT_VERSION`), released as tag `vX.Y.Z`.
Development builds are pre-releases tagged `vX.Y.Z-dev-YYYY-MM-DD-SHA7`.

## 1.0.0 (unreleased)

First release of the on-device design: Alpine's own packages, with
musl's libc patched by the ish-compat apk trigger.

- Syscall fixups: clock_nanosleep and the time64 clock calls,
  futex_time64 and the futex operations iSH lacks, close_range,
  faccessat2, fchmodat2, timer_create, timerfd_create, prctl dumpable,
  recvmsg on unnamed AF_UNIX peers, AF_UNIX SOCK_SEQPACKET, madvise
  MADV_DONTNEED, extra clock ids.
- Instruction emulation: SSE/SSE2 packed float ops iSH lacks, SSE3,
  SSSE3, SSE4.1 integer ops and popcnt, x87 fyl2xp1, fprem1, fptan,
  fsincos.
- rep/repne prefixes in front of non-string instructions (OpenBLAS)
  are replaced by a no-op prefix in the code.
- gs-prefix repair, applied by mapping patched pages so iSH retranslates
  them.
- Works on the App Store iSH (1.3.2), which raises SIGSYS for missing
  syscalls, and keeps its signal handlers when programs set their own.
- Emulated instructions of 5 bytes or more are translated to a thunk
  call after the first trap (about 10x faster than a signal).
- Cancellable syscalls skip numbers known to be missing; clock_gettime
  goes through the vDSO with a fallback for clocks iSH rejects.
- `fix-code` rewrites, in installed binaries, the SSE instructions iSH
  executes wrongly without trapping (shufpd, shufps, movlhps, movhlps,
  cmpps, cmppd): same-length rewrites in place, longer fixes as jumps to
  a stub segment appended to the file. GCC 15 miscompiled varargs calls
  on the device before. The apk trigger runs it on every package change;
  it decodes only the functions around candidate bytes.
- no_new_privs and seccomp filters are accepted and not enforced (iSH
  is a single user's tool with nothing to isolate), so OpenSSH 10's
  sshd works.
- The layer's signal handlers restore CF and OF on return (iSH's
  sigreturn does not).
- Login shells set `GODEBUG=asyncpreemptoff=1`: iSH shares one signal
  stack between threads, which made Go programs crash or hang.
- `patch-libc --undo` restores Alpine's libc exactly; `--check` reports
  the state and reads only the ELF headers.
- `fix-code` turns sites of instructions iSH lacks into direct calls to
  the layer's emulation (about 2 us instead of a 30 us signal), guarded
  by `ISH_ABI_MARK`; `scripts/insn-probe.sh` generates the table of such
  instructions. Stubs can take a following branch, and code addresses in
  data are found from relocations in position-independent files, so
  fewer sites are refused.
- Same-length run-time fixes (rep prefixes) are also written back to the
  file, so later processes never trap there.
- In Go programs, `fix-code` makes syscalls iSH lacks return ENOSYS
  instead of SIGSYS (Go's os/exec probes pidfd_open): gh, git-lfs and
  the go tool can start processes.
- Code that JITs rewrite in place takes effect: writable and executable
  memory stays read-only but for four pages, and a write fault drops the
  page's stale translations. npm install and Express work.
- Shared futex waits are capped at 10 ms (iSH loses wakeups between
  processes), and recvmsg reports every passed fd: Python's
  multiprocessing works with fork, spawn and forkserver.
- Interfaces through netlink and SIOCGIF* ioctls (`ip addr`,
  getifaddrs, Node's os.networkInterfaces), and /proc/loadavg,
  /proc/net/dev, /proc/PID/statm and /proc/stat's cpu fields (procps
  uptime, psutil).
- `ish-strace`: a syscall log from the layer (`ISH_STRACE=FILE`).
- statx and faccessat2 are skipped (stubs in iSH): one syscall per stat.
- Login shells set `OPENBLAS_CORETYPE=Northwood` and `OPENSSL_ia32cap`
  without SSE2: numpy's dgemm 14x and RSA 2.7x faster in iSH.
