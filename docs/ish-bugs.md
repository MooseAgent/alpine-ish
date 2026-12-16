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
| futexes are keyed by process and address, so a wakeup from another process never arrives | Python's multiprocessing Pool hung (named semaphores) | shared waits (no FUTEX_PRIVATE) last at most 10 ms and then report a wakeup; the caller checks again |
| recvmsg reports the control length of the host's one-fd message: 3 fds on a 64-bit host | Python's forkserver failed ("Len is 3 but msg[0] is 8") | recvmsg reports the length of the control message it wrote |
| no netlink, no SIOCGIF* ioctls, no /proc/net | `ip addr`, getifaddrs, if_nametoindex, Node's os.networkInterfaces failed | the layer answers NETLINK_ROUTE link, address and route dumps and the ioctls with `lo` and `eth0`, which holds the addresses iOS uses for outgoing traffic (prefix lengths /24 and /64 are assumed) |
| /proc/loadavg and /proc/net/dev missing, /proc/PID/statm all zeros, four of ten fields in /proc/stat's cpu line | procps `uptime`, psutil | made up when opened, from sysinfo, the maps file and the real /proc/stat |
| statx and faccessat2 are stubs that return ENOSYS | musl made two syscalls per stat | skipped |
| clocks BOOTTIME, MONOTONIC_RAW/COARSE, *_CPUTIME rejected | EINVAL | mapped to supported clocks |
| timer_create with NULL sigevent faults; SIGEV_SIGNAL timers never fire | Python signal.setitimer users, timeouts | turned into SIGEV_THREAD_ID |
| prctl PR_SET/GET_DUMPABLE | EINVAL | reports the default |
| recvmsg on an unnamed AF_UNIX peer | EINVAL after consuming data and fds | ask for no address on stream sockets |
| no AF_UNIX SOCK_SEQPACKET | Rust's process spawning | use SOCK_STREAM |
| madvise(MADV_DONTNEED) does nothing | allocators read stale data | zero-fill the range |
| missing SSE/SSE2 ops (movmskps, sqrtps, rcpps, rsqrtps, min/max/div ps/pd, cvt*) | SIGILL | emulated; in dynamic binaries `fix-code` turns each site into a direct call to the emulation (about 2 us instead of a 30 us signal) |
| no SSE3, SSSE3 or SSE4.1, no popcnt, though some Alpine packages use them (rhash-libs is built with -msse4; OpenBLAS picks SSE3 kernels) | SIGILL | emulated |
| rep/repne prefix in front of a non-string instruction | SIGILL (OpenBLAS's KATMAI kernels) | prefix replaced by a ds prefix in the code |
| x87 fyl2xp1, fprem1, fptan, fsincos missing | SIGILL in libm (log1p, remainder) | emulated |
| a gs prefix before an operand-size prefix (65 66) is dropped | TLS accesses fault near 4 GiB (Rust, Node, LLVM) | prefixes reordered in the code |
| shufpd with the same register for both operands and imm&3 = 1 (swap the halves) writes the low half before reading it | wrong results, no crash: GCC 15's own code (varargs calls compiled wrongly), numpy's FFT, scipy, cmake, LLVM; 2,024 sites in 98 files of the test image | `fix-code` rewrites it as `pshufd $0x4e` (same length, same result) in installed binaries, from the apk trigger |
| cmpps is executed as cmppd, and cmppd compares only the low half | wrong results, no crash: numpy, scipy, node, LLVM | `fix-code` replaces them with per-lane cmpss/cmpsd in a stub |
| movlhps/movhlps (register forms) read a general register as a memory address | wrong results, no crash: OpenBLAS, numpy, scipy | `fix-code` replaces them with unpcklpd, unpckhpd and pshufd |
| shufps writes lane 0 before reading lane 1, and with the same register reads lanes it already wrote | wrong results for some masks: OpenBLAS, numpy, scipy, rustc, php | `fix-code` replaces them with pshufd plus a shufps mask iSH gets right |
| (the four rows above) | 79 of the 17,636 sites in the full test image cannot take a stub safely (a branch may land inside the instructions the jump would cover) and stay wrong | `fix-code -n -v PATH` counts them |
| emulated writes never drop translated code; only unmapping does | JITs that write code into writable and executable memory run stale code: V8 made `npm install` and Express fail at random | the layer keeps such memory read-only but for the four pages written last; a write elsewhere faults, and the handler drops that page's translations by rewriting a byte through /proc/PID/mem. A page rewritten after it ran, while still open, keeps stale code |
| build 494 raises SIGSYS for a missing syscall in programs that bypass musl | Go 1.23+ os/exec probes pidfd_open, so gh, git-lfs and the go tool died starting a process | `fix-code` routes each `int $0x80` in Go programs through a stub that returns ENOSYS for syscalls missing from iSH's table, when CPUID shows iSH's CPU |
| CPUID reports SSE2 without SSE, and the x87 is slow | OpenBLAS picked Pentium III kernels (x87 doubles); OpenSSL's SSE2 big-number code is slow | the login profile sets `OPENBLAS_CORETYPE=Northwood` (numpy dgemm 14x faster) and `OPENSSL_ia32cap` without SSE2 (RSA 2.7x faster) |
| no seccomp; prctl PR_SET_NO_NEW_PRIVS gives EINVAL | OpenSSH 10's sshd-auth exits, so `ssh` to the device fails | the layer accepts both and enforces nothing: iSH is one user's tool, with nothing to isolate |
| sigreturn keeps the old CF and OF | an emulated ptest or popcnt returned stale CF | the layer's handlers return through `__ish_sigreturn`, which loads the flags with popfl first |
| one alternate signal stack per process instead of per thread | Go programs (gh, hugo) crash or hang at random: Go preempts goroutines with SIGURG, and handlers on two threads overwrite each other's frames | the login profile sets `GODEBUG=asyncpreemptoff=1`; static Go binaries such as the `go` tool can still crash on other signals |

## Need a fixed iSH

| bug | effect | status |
|---|---|---|
| no ptrace beyond TRACEME/PEEK/POKE/GETREGS (no PTRACE_SETOPTIONS or PTRACE_SYSCALL) | strace, gdb | open; `ish-strace` logs the syscalls made through musl instead |
| `go build` corrupts its heap ("found bad pointer in Go heap") or times out | the go tool cannot build; Go programs run | open, not diagnosed; the per-process signal stack is suspected |
| Node.js 26 crashes at startup on upstream master; on build 494, console.log writes nothing to the Linux build's passthrough stdout (a pipe or pty works) | none in the app | open |
| sigtimedwait does not return pending signals | rare | open |
| FPU and SSE state not saved across signal handlers | handlers that use floats corrupt the interrupted code | open; the layer's own handler saves xmm0-7 |
| fxam does not report empty registers | rare | open |
| fprem sets no quotient bits | the layer derives them itself | open |
| fsin/fcos in double precision | small x87 differences | open |
| MREMAP_FIXED missing | rare | open |
| `tmux kill-server` makes the Linux CLI build exit with SIGTERM | test harness only | open |

## Test harness only

The Linux command-line build of iSH, used for testing, has bugs that the
iOS app does not. Two are patched in `ish-patches/harness/`: timed futex
waits hang (a REALTIME condvar is given a MONOTONIC deadline), and poll
on regular files hangs (epoll returns EPERM). Build 494's command-line
build also creates no device nodes (the app does at boot), so
`scripts/lib.sh` creates them in the test rootfs.
