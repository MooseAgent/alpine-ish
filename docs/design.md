# Design

## Goal

Keep a current Alpine image usable on iSH with as little ongoing work as
possible. iSH has seen little development for years, so the image has to
work around its gaps. Alpine moves on every day, so those workarounds have
to keep working when Alpine's packages change, without us rebuilding or
hosting packages.

## Where a fix can go

iSH's kernel is the emulator inside the iOS app. An image is only a
filesystem, so it cannot change the kernel. Inside the filesystem, the
first code that runs in nearly every process is musl's dynamic loader,
`/lib/ld-musl-i386.so.1`, which is also libc. Every dynamically linked
Alpine program goes through it.

Options that were tried or considered:

| approach | result |
|---|---|
| rebuilt musl in our own apk repository | works, but needs a hosted repository, a signing key, and a rebuild for every musl release; `apk add build-base` silently replaced a tag-pinned musl with Alpine's |
| `LD_PRELOAD` library | works with stock musl, but processes started with a clean environment (OpenRC services, `env -i`, sudo) miss it |
| rewriting instructions in installed binaries | unsafe as a general method (linear disassembly of x86 cannot always tell code from data); used narrowly for instructions iSH executes wrongly without trapping, which nothing at run time can catch (see below) |
| patch Alpine's libc on the device from an apk trigger | chosen |

## How the patch works

`compat/patch-libc.c` edits the libc file. All original bytes it changes
are stored in a header in the appended code, so `--undo` restores the file
exactly.

1. The layer (the "blob", built from `compat/*.c` and `*.s` with no
   relocations) is appended as a new PT_LOAD segment. It reuses the
   PT_GNU_STACK program header, which musl only reads for a stack size
   hint.
2. The ELF entry point moves to the blob's entry shim (`entry.s`). Before
   musl runs, the shim installs the SIGILL, SIGSEGV and SIGSYS handlers
   with raw syscalls and sets AT_SYSINFO in the auxiliary vector to the
   layer's syscall trampoline. musl installs that as `%gs:16` in every
   thread, so every non-cancellable syscall goes through it.
3. Cancellable syscalls use `int $0x80` inside `__syscall_cp_asm`. The 8
   bytes before it become a call to `__ish_cp_pre`, which skips numbers
   known to be missing, and the 5 bytes after it a jump to
   `__ish_cp_ret`, which sends failed calls to the same fixup. The
   `int $0x80` stays inside musl's `__cp_begin..__cp_end` range, so
   thread cancellation works.
4. Two exported symbols point at wrappers. `recvmsg`: iSH consumes the
   data before failing, so it needs fixing before the call.
   `__clock_gettime64`: musl answers through iSH's vDSO, which rejects
   some clocks; the wrapper retries those through the emulation.

The fixup (`ish_compat.c`) mostly sees calls that failed. A call that
succeeds is not touched, so when an iSH version gains a feature the
emulation simply stops running. A number that failed once is recorded
in `__ish_skip`, and later calls go straight to the emulation. A few
numbers are in `__ish_skip` from the start, because their successful
calls matter too: rt_sigaction (see below), open and openat (some /proc
files), mmap2, mprotect and munmap (writable code, below), futex (shared
waits, below), and statx and faccessat2, which iSH answers with ENOSYS
anyway. With `ISH_STRACE=FILE` set, every number goes this way and each
call is logged to FILE; `ish-strace` shows that log with syscall names,
since iSH has no ptrace for strace.

## iSH versions

Users run the App Store iSH (1.3.2, build 494, May 2023), so the tests
pin that build. It differs from current upstream master in ways the
layer has to handle:

- A missing syscall raises SIGSYS (master returns ENOSYS). The layer's
  SIGSYS handler emulates the call or returns ENOSYS, as Linux would.
  Each number traps at most once per process; after that `__ish_skip`
  routes it to the emulation without a syscall.
- The layer must keep its signal handlers even when a program sets its
  own: procps and vim install handlers for SIGSYS, and Python's
  faulthandler for SIGILL and SIGSEGV. rt_sigaction is in `__ish_skip`
  from the start, so it always reaches `__ish_sigaction`, which records
  the program's handler for these three signals and leaves the layer's
  in place. A fault the layer cannot handle is passed to the program's
  handler, or to the default action. SIGSYS is never passed on.

Steps 3 and 4 depend on musl's code. They need an exact byte pattern
and an exact symbol name. If a musl release changes them, `patch-libc`
refuses, prints a warning from the trigger, and leaves stock musl in
place. The system keeps working, only without the layer, and the weekly
CI run fails, which flags the change.

## Updates

`ish-compat` declares `triggers="ish-compat.trigger=/lib"`. apk runs the
trigger after any transaction that changed `/lib`, including a musl
upgrade, so the new libc is patched before apk exits. The patched file is
written next to the original, started once as a program (the loader
prints its version), and renamed over the original. Running processes
keep the old file.

The image installs `ish-compat` from a file (`apk add --allow-untrusted`).
apk records it in `/etc/apk/world` by checksum and leaves it alone on
upgrades. A copy stays in `/usr/share/ish-compat/` for reinstalling.
A newer layer comes with a newer image, or with the `.apk` attached to
each release.

## Kernel views iSH lacks

Some failures are not missing syscalls but missing or empty views of
the kernel, and apps only need a plausible answer (`ish_views.c`):

- Networking belongs to iOS; iSH passes sockets through but has no
  netlink, no interface ioctls and no /proc/net. Apps only list
  interfaces and addresses. The layer reports `lo` and `eth0`, which
  holds the addresses iOS picks for outgoing traffic (a UDP connect,
  which sends nothing, then getsockname). A NETLINK_ROUTE socket is the
  read end of a pipe whose write end is closed: iSH fails every socket
  call and write() on it with EBADF, which brings the call to the layer,
  and poll() finds it readable. Link, address and route dumps are
  answered.
- /proc/loadavg and /proc/net/dev are missing, /proc/PID/statm is all
  zeros and /proc/stat's cpu line has four of ten fields. Opening one
  gives a pipe holding the text; seeking it back to 0, as procps does
  with a kept fd, refills it.

## Code that changes after iSH translated it

iSH translates code a page at a time and drops a page's translations
only when the page is unmapped or written by the kernel (a copy-on-write
fault, /proc/PID/mem); the emulated program's own stores never drop
them. Two consequences:

- The layer's own run-time patches write the patched pages to a
  temporary file and map it over the old pages with MAP_FIXED, which
  replaces them in one step. A fix of the same length (a rep prefix
  turned into a ds prefix, prefixes reordered) is also written to the
  file the code came from, so later processes never trap there.
- A JIT that writes code into writable and executable memory runs stale
  code (V8: Node.js and npm). iSH ignores PROT_EXEC and PROT_READ, so
  the only fault available is a write to a read-only page. The layer
  keeps such memory read-only except for the four pages written last. A
  write elsewhere faults; the handler rewrites one byte of the page
  through /proc/PID/mem, which drops its translations and gives it a
  private copy atomically, makes it writable and makes the oldest open
  page read-only again. Any change to the memory map closes all four. A
  page rewritten after it ran, while it is still open, keeps stale code;
  V8 rarely does that, and npm install and Express now pass.

## Memory shared between processes

iSH keys futexes by process and address, so a FUTEX_WAKE from another
process never reaches a waiter on shared memory (named semaphores,
process-shared pthread objects; Python's multiprocessing hung). Shared
waits, those without FUTEX_PRIVATE, last at most 10 ms and then report a
wakeup. Every futex user must tolerate spurious wakeups: it checks the
value and waits again.

## Instruction emulation

The SIGILL handler decodes the faulting instruction and computes it in C.
iSH does not save SSE or x87 state in signal frames, so the handler's
entry saves xmm0-7 before any C code runs (`ish_traps_s.s`). The C code
is compiled without vectorization, so it cannot use the instructions it
emulates. For x87, iSH does not track empty registers, so the handler pops
all eight, computes, and pushes them back in the right order.

A signal costs 20 to 40 us in iSH, and emulated instructions usually sit
in loops. So after the first trap, an instruction of 5 bytes or more is
replaced by a jump to a small per-site stub, which calls
`__ish_xlat_thunk`: it saves the registers and flags into the same array
a signal context has, runs the same C emulation on a copy of the original
instruction, and restores everything, flags included. That costs about
2 us. Shorter instructions (most x87 ones, divps, cvtdq2pd with register
operands) cannot hold the 5-byte jump without overwriting the next
instruction, which may be a branch target, so they stay on the signal
path. `tests/bench/bench.c` measures these paths.

Two iSH limits show through on the signal path:

- `sigreturn` keeps the old CF and OF, so `ptest` and `popcnt` return
  with the right ZF but stale CF/OF the first time. The thunk sets all
  flags with `popf`, so later executions are right.
- iSH computes `fsin`/`fcos` in double precision, which the fptan and
  fsincos emulation uses.

## Instructions iSH executes wrongly

Some SSE instructions run without any error but give wrong results in
iSH (docs/ish-bugs.md). Nothing traps, so the layer never sees them. The
only place to fix them is the code itself, before it runs.

### Where the fix goes

iSH has its own kernel-level VFS. The root filesystem is "fakefs": file
data are ordinary files in the app's container, and modes, owners, inode
numbers and device nodes live in a SQLite database next to them. A file
mapping in a guest process is a host `mmap(MAP_PRIVATE)` of that file,
so all processes share the host page cache, and iSH translates code
lazily, page by page, in each process. iSH also has a tmpfs, but its
files cannot be mapped. A filesystem driver of our own (an overlay that
serves fixed bytes) would have to live in the app, so it is out of
reach.

That leaves two places:

| | fix in memory at load time (in the layer) | fix the files (fix-code) |
|---|---|---|
| cost per process | find the file's fixes, copy-on-write every touched code page (16 KB host pages on iOS), no page sharing between processes | none |
| cost per install | write a small index | analyse the changed files, write a few bytes per site plus a small segment |
| static binaries, processes without the layer | not fixed | fixed |
| `apk audit` | clean | lists the files |

Fixing the files wins: the work is done once per package version
instead of once per process start, and the fixed code is shared.

### How fix-code works

The apk trigger runs `fix-code` on every directory a package changed,
on files whose status changed since its last run; installing or
upgrading ish-compat checks every binary. fix-code is static and runs
emulated, so the analysis is built around what is cheap in iSH:

1. One pass over the code finds the byte 0F with `repne scasb`, which
   iSH runs as a native loop (about 270 MB/s, twice a C loop). Only the
   pairs 0F 12, 0F 16, 0F C2, 0F C6 can start a wrong instruction, and
   the opcodes in `ish_insn.h` one iSH lacks; a cheap check on the
   following bytes keeps few candidates. In Go programs the pair CD 80
   (`int $0x80`) is a candidate too.
2. Only the function around a candidate is decoded, from its start
   (from `.eh_frame_hdr`, the symbol tables, and Go's `.gopclntab`,
   whose offsets start at the text address in Go's moduledata), so the
   instruction boundaries are those of a full linear sweep. On the
   1,264 ELF files of the full test image it finds exactly the sites a
   full sweep finds, while decoding 1 to 6% of the code.
3. A fix of the same length (`shufpd` swap) is written in place: 5
   bytes. Other fixes are longer. The site becomes `jmp stub` and the
   stub, in a new segment at the end of the file, runs the correct code
   and jumps back. A site shorter than 5 bytes takes the following
   instructions with it, if they are straight-line code that no branch
   can enter: direct jumps from anywhere in the file (E9 and 0F 8x byte
   patterns, again found with `repne scasb`), short jumps near the site,
   code addresses in data (in a position-independent file, only words
   that an R_386_RELATIVE relocation covers), and the jump tables of the
   function (read from the displacements of its memory operands). A
   function with an indirect jump whose table cannot be found keeps its
   sites unfixed. A stub can also take a following jump, conditional
   jump or return, re-encoded.
4. Writes are in place: the stubs, then the program header (the PT_NOTE
   entry becomes the stub segment's PT_LOAD; Go's linker puts PT_NOTE
   first, so there a header is appended after the others, in the free
   bytes after the table), then the sites. Every
   fix gives the result the original gives on a real CPU, so any prefix
   of these writes leaves a correct file, and the file stays correct on
   any x86 CPU. Only a file that a running process has mapped (checked
   in `/proc/*/maps`) is written as a new copy and renamed over the old
   one, because the old process would see jumps to a segment it never
   mapped.

| wrong form | replacement |
|---|---|
| `shufpd $1,x,x` | `pshufd $0x4e,x,x` (in place) |
| `movlhps s,d` | `unpcklpd s,d`; same register: `pshufd $0x44` |
| `movhlps s,d` | `unpckhpd s,d; pshufd $0x4e,d,d`; same register: `pshufd $0xee` |
| `shufps` masks iSH gets wrong | `pshufd` on d, then a `shufps` whose first two lanes stay put; same register: `pshufd` |
| `cmppd`, `cmpps` | `cmpsd`/`cmpss` per lane, through 48 or 64 bytes of stack below %esp (moved first, so a signal cannot overwrite it) |
| an instruction iSH lacks (dynamic files) | a call to the layer's emulator through `%gs:16` when the word before `__ish_vsyscall` is `ISH_ABI_MARK`, else the instruction itself |
| `int $0x80` in Go code | -ENOSYS for a syscall missing from iSH's table when CPUID leaf 1 has SSE2 without SSE (only iSH's CPU), else the syscall |

The replacements use only instructions iSH executes correctly, and
change no flags. On the full test image, all but 79 of the 17,636 wrong
sites are fixed, and 39,403 of the 40,185 sites of instructions iSH
lacks; the rest sit where no stub can go safely. Every replacement runs
the original instruction or its exact result on a real CPU or without
the layer. `tests/probe/insn-probe.c` (run by `scripts/insn-probe.sh`) checks
every 0F, 0F 38 and 0F 3A encoding natively and in iSH and generates
`ish_insn.h`. Checks: `tests/unit/fixseq.c` and `emuseq.c` compare
every form with native output inside iSH, and running the Python suite
natively before and after fixing every binary of the image gives
identical results, through the layer and without it.

`apk audit` lists rewritten files as changed; `apk fix PKG` restores
Alpine's file, and the trigger then fixes it again.

## CPU feature choices

iSH's CPUID reports SSE2 without SSE, and its x87 is slow. Libraries
that pick code by CPUID then choose badly: OpenBLAS took its Pentium III
kernels, which compute doubles on the x87, and OpenSSL's SSE2
big-number code is slower in iSH than its integer code. The login
profile sets `OPENBLAS_CORETYPE=Northwood` and `OPENSSL_ia32cap`
without SSE2 when they are unset (numpy dgemm 14x faster, RSA-2048
signatures 2.7x).

## Testing

`scripts/test.sh` runs everything in the iSH Linux command-line build,
pinned to the App Store build (`ISH_COMMIT`), with two harness patches
for host-only bugs (`ish-patches/harness/`). The test rootfs gets the
device nodes the app creates at boot, and the test packages are
installed natively; the cli suite checks `apk add` and the trigger inside
iSH separately.

- Unit tests (`tests/unit/`) compare output in iSH with the same binary on
  real hardware. `tests/unit/allowed-diffs.txt` lists the accepted
  differences.
- Suites (`tests/suites/`) are shell and Python checks. Results are
  compared with `tests/expected/`, and a test that should pass and fails
  makes the run fail.
- The launch sweep (`scripts/sweep.sh`) starts every program from
  `tests/packages-sweep.txt` with `--version`, natively and in iSH, and
  lists programs that crash or hang only in iSH.
- `scripts/gap-report.sh` lists the missing syscalls and illegal
  instructions iSH logged during the tests. After an Alpine update, a
  new row here usually points at the next thing to emulate.
