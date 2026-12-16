# Changelog

Versions of the ish-compat layer (`COMPAT_VERSION`). Image releases are
tagged `v<alpine version>-compat<compat version>`.

## 1.0.0 (2026-12-14)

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
- `patch-libc --undo` restores Alpine's libc exactly; `--check` reports
  the state.
