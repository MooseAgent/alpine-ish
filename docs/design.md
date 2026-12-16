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
| rewriting instructions in installed binaries | unsafe: linear disassembly of x86 cannot reliably tell code from data |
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
   musl runs, the shim installs the SIGILL/SIGSEGV handlers with raw
   syscalls and edits the auxiliary vector. AT_SYSINFO becomes the
   layer's syscall trampoline, which musl then installs as `%gs:16` in
   every thread; every non-cancellable syscall goes through it.
   AT_SYSINFO_EHDR becomes 0, so musl skips iSH's vDSO and its
   clock_gettime, which rejects clocks the fixup can map.
3. Cancellable syscalls use `int $0x80` inside `__syscall_cp_asm`. The 5
   bytes after that instruction become a jump to `__ish_cp_ret`, which
   sends failed calls to the same fixup. The `int $0x80` stays inside
   musl's `__cp_begin..__cp_end` range, so thread cancellation works.
4. The exported `recvmsg` symbol points at a wrapper. iSH consumes the
   data before failing, so this one needs fixing before the call.

The fixup (`ish_compat.c`) only sees calls that failed. A call that
succeeds is never touched, so when an iSH version gains a feature the
emulation simply stops running.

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

Two iSH limits show through:

- `sigreturn` keeps the old CF and OF, so `ptest` and `popcnt` return
  with the right ZF but stale CF/OF.
- iSH computes `fsin`/`fcos` in double precision, which the fptan and
  fsincos emulation uses.

## Code patching at run time

The SIGSEGV handler fixes the gs-prefix bug by reordering prefixes in the
faulting code. iSH keeps running code it has already translated when that
code is overwritten in place, but drops translations of pages that are
unmapped. So the handler writes the patched pages to a temporary file
and maps it over the old pages with MAP_FIXED. That replaces them in one
step, and other threads never see a gap.

## Testing

`scripts/test.sh` runs everything in the iSH Linux command-line build,
pinned to one iSH commit (`ISH_COMMIT`), with two harness patches for
host-only bugs (`ish-patches/harness/`).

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
