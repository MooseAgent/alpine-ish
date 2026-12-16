# Known iSH bugs

Found while testing Alpine 3.25 against iSH commit `35bf43d1` (Dec 2026).
"Layer" means `compat/` works around it. "iSH patch" means a fix is in
`ish-patches/upstream/` and has been tested with the Linux CLI build.

## Worked around in the layer

| bug | effect | how |
|---|---|---|
| clock_nanosleep, clock_*_time64, futex_time64, close_range, faccessat2, fchmodat2 missing | ENOSYS in libc calls | emulated with older syscalls |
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
| a gs prefix before an operand-size prefix (65 66) is dropped | TLS accesses fault near 4 GiB (Rust, Node, LLVM) | prefixes reordered in the code (iSH patch 0001 fixes the cause) |

## Need a fixed iSH

| bug | effect | status |
|---|---|---|
| cmpps is executed as cmppd | wrong results, no crash: numpy, scipy, OpenBLAS | iSH patch 0002 |
| movlhps/movhlps (register forms) read a general register as a memory address | wrong results, no crash: numpy's FFT, and any other code that uses them | iSH patch 0002 |
| shufps/shufpd overwrite the destination while reading it | wrong results for some shuffle masks | iSH patch 0002 |
| sigreturn keeps the old CF and OF | emulated ptest/popcnt return stale CF | iSH patch 0003 |
| translated code is not invalidated when it is overwritten in place | JITs and self-modifying code see old code | open; the layer maps patched pages instead |
| no seccomp | OpenSSH 10 `sshd` exits; use dropbear | open |
| Node.js 18 to 26 crash at startup | node, npm unusable | open, not diagnosed |
| GCC 15 miscompiles calls with varargs when run inside iSH | C code compiled on the device can be wrong (likely also why the pip C-extension test fails) | iSH patch 0002: the miscompile comes from the SSE bugs above hitting GCC's own code; with the patch GCC 15 is correct. GCC 10 (Alpine 3.14) is not affected |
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

The Linux command-line build of iSH, used for testing, has two bugs that
the iOS app does not. Both are patched in `ish-patches/harness/`:
timed futex waits hang (a REALTIME condvar is given a MONOTONIC
deadline), and poll on regular files hangs (epoll returns EPERM).
