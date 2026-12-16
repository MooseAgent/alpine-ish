# Known iSH bugs

Found while testing Alpine 3.25 on the App Store iSH (1.3.2, build 494)
and on upstream master (`35bf43d1`, Dec 2026). Unless noted, a bug is in
both. "Layer" means `compat/` works around it. The rest needs a change
to iSH, which App Store users only get with a new app release; fixes for
the SSE and sigreturn bugs were written and tested during development
(see `ish-patches/upstream/` in commit `3fa1aff`) but are not part of
this project.

## Worked around in the layer

| bug | effect | how |
|---|---|---|
| clock_nanosleep, clock_*_time64, futex_time64, close_range, faccessat2, fchmodat2 missing | ENOSYS in libc calls | emulated with older syscalls |
| build 494 raises SIGSYS for a missing syscall instead of returning ENOSYS | the process dies (`Bad system call`) | SIGSYS handler emulates the call or returns ENOSYS |
| build 494 kills the remaining threads when pid 1 exits | test harness only | tests do not run as pid 1 |
| build 494 rejects TCP_KEEPIDLE, TCP_KEEPINTVL and TCP_KEEPCNT | Node's fetch could not connect | accepted; keepalive stays on with default timing |
| futex ops other than WAIT/WAKE/REQUEUE, and FUTEX_CLOCK_REALTIME | condvars with timeouts, sem_timedwait | emulated (`emu_futex`) |
| clocks BOOTTIME, MONOTONIC_RAW/COARSE, *_CPUTIME rejected | EINVAL | mapped to supported clocks |
| timer_create with NULL sigevent faults; SIGEV_SIGNAL timers never fire | Python signal.setitimer users, timeouts | turned into SIGEV_THREAD_ID |
| prctl PR_SET/GET_DUMPABLE | EINVAL | reports the default |
| recvmsg on an unnamed AF_UNIX peer | EINVAL after consuming data and fds | ask for no address on stream sockets |
| no AF_UNIX SOCK_SEQPACKET | Rust's process spawning | use SOCK_STREAM |
| madvise(MADV_DONTNEED) does nothing | allocators read stale data | zero-fill the range |
| missing SSE/SSE2 ops (movmskps, sqrtps, rcpps, rsqrtps, min/max/div ps/pd, cvt*) | SIGILL | emulated |
| no SSE3, SSSE3 or SSE4.1, no popcnt, though some Alpine packages use them (rhash-libs is built with -msse4; OpenBLAS picks SSE3 kernels) | SIGILL | emulated |
| rep/repne prefix in front of a non-string instruction | SIGILL (OpenBLAS's KATMAI kernels) | prefix replaced by a ds prefix in the code |
| x87 fyl2xp1, fprem1, fptan, fsincos missing | SIGILL in libm (log1p, remainder) | emulated |
| a gs prefix before an operand-size prefix (65 66) is dropped | TLS accesses fault near 4 GiB (Rust, Node, LLVM) | prefixes reordered in the code |

## Need a fixed iSH

| bug | effect | status |
|---|---|---|
| cmpps is executed as cmppd | wrong results, no crash: numpy, scipy, OpenBLAS | needs iSH |
| movlhps/movhlps (register forms) read a general register as a memory address | wrong results, no crash: numpy's FFT, and any other code that uses them | needs iSH |
| shufps/shufpd overwrite the destination while reading it | wrong results for some shuffle masks | needs iSH |
| sigreturn keeps the old CF and OF | ptest/popcnt emulated in a signal return stale CF | translated sites are right (the thunk sets flags with popf) |
| translated code is not invalidated when it is overwritten in place | JITs and self-modifying code see old code | open; the layer maps patched pages instead |
| no seccomp | OpenSSH 10 `sshd` exits; use dropbear | open |
| Node.js 26: crashes at startup on upstream master; on build 494 it runs, but npm install aborts in V8 (`Check failed`) and console.log writes nothing to the Linux build's passthrough stdout (a pipe or pty works) | npm unusable | open, not diagnosed; the silent SSE bugs are a likely cause |
| GCC 15 miscompiles calls with varargs when run inside iSH | C code compiled on the device can be wrong (likely also why the pip C-extension test fails) | needs iSH: with the SSE fixes above applied, GCC 15 compiles the test correctly, so those bugs hit GCC's own code. GCC 10 (Alpine 3.14) is not affected |
| no /proc/loadavg | procps `uptime`, psutil | open |
| sigtimedwait does not return pending signals | rare | open |
| FPU and SSE state not saved across signal handlers | handlers that use floats corrupt the interrupted code | open; the layer's own handler saves xmm0-7 |
| fxam does not report empty registers | rare | open |
| fprem sets no quotient bits | the layer derives them itself | open |
| fsin/fcos in double precision | small x87 differences | open |
| MREMAP_FIXED missing | rare | open |
| multiprocessing forkserver gets 3 of 8 passed fds | Python multiprocessing default start method | open |
| `tmux kill-server` makes the Linux CLI build exit with SIGTERM | test harness only | open |

## Test harness only

The Linux command-line build of iSH, used for testing, has bugs that the
iOS app does not. Two are patched in `ish-patches/harness/`: timed futex
waits hang (a REALTIME condvar is given a MONOTONIC deadline), and poll
on regular files hangs (epoll returns EPERM). Build 494's command-line
build also creates no device nodes (the app does at boot), so
`scripts/lib.sh` creates them in the test rootfs.
