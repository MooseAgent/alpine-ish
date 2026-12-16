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

The fixup (`ish_compat.c`) only sees calls that failed. A call that
succeeds is never touched, so when an iSH version gains a feature the
emulation simply stops running. A number that failed once is recorded
in `__ish_skip`, and later calls go straight to the emulation.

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

## Code patching at run time

iSH keeps running code it has already translated when that code is
overwritten in place, but drops translations of pages that are
unmapped. So all run-time patches (the gs-prefix repair, rep-prefix
repair, instruction translation) write the patched pages to a temporary
file and map it over the old pages with MAP_FIXED. That replaces them in
one step, and other threads never see a gap. The stubs live in fresh
pages that iSH has never translated.

## Instructions iSH executes wrongly

Some SSE instructions run without any error but give wrong results in
iSH (docs/ish-bugs.md). Nothing traps, so the layer never sees them. The
only place to fix them is the code itself, before it runs.

`fix-code` (from the same package) rewrites them in installed files. The
apk trigger runs it on every directory a package changed, on the files
whose status changed since its last run; installing or upgrading
ish-compat checks every binary. It decodes each executable section
linearly, as objdump does (`x86len.h`; its instruction boundaries match
objdump's on the 1,264 ELF files of the full test image, except inside
data embedded in hand-written assembly). A site is rewritten only after
a run of valid instructions and only into an instruction of the same
length that gives the result the original gives on a real CPU, so the
file stays correct on any x86 CPU. The new file replaces the old one by
rename, keeping mode, owner and times.

Rewritten now: `shufpd $1,%xmmN,%xmmN` to `pshufd $0x4e,%xmmN,%xmmN`.
The other wrong forms (register movlhps/movhlps, some shufps masks,
cmpps, cmppd) are 3 to 5 bytes with no same-length equivalent; they
would need a jump to a stub in a new segment. `fix-code -n -v PATH`
counts them.

`apk audit` lists rewritten files as changed; `apk fix PKG` restores
Alpine's file, and the trigger then fixes it again.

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
