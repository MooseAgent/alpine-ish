# Maintaining

The image is the official Alpine minirootfs, upgraded from Alpine's
repositories, plus the `ish-compat` package. Most of the time nothing
needs doing: CI builds a new image when Alpine makes a point release and
re-tests every week against the current Alpine packages.

## What CI does

`.github/workflows/build.yml` runs on GitHub-hosted Ubuntu runners
(Docker runs the i386 Alpine containers natively).

- Daily, `scripts/check-upstream.sh` lists Alpine versions with no release
  for the current `COMPAT_VERSION`. For each one CI builds the image, runs
  the full tests and the launch sweep, and publishes a GitHub release
  tagged `v<alpine>-compat<compat>`.
- Weekly, CI rebuilds and re-tests the newest version without releasing.
  Alpine packages change every day, so this is how a package that stopped
  working in iSH gets noticed. A regression fails the run.
- Pull requests and pushes build and run the smoke tests.

No secrets are needed: the release uses the workflow's own token.

## Local use

Needs Docker, plus clang, lld, meson, ninja and the libarchive and sqlite
headers for building iSH (`apt install clang lld meson ninja-build
libarchive-dev libsqlite3-dev`).

```
scripts/build-image.sh latest      # or v3.25, or 3.25.0 -> out/3.25.0/
scripts/test.sh smoke 3.25.0       # about 5 minutes (2-core machine)
scripts/test.sh full 3.25.0        # about 1.5 hours
scripts/sweep.sh 3.25.0            # launch sweep, about 40 minutes
```

Behind a TLS-intercepting proxy, set `HTTPS_PROXY` and point
`EXTRA_CA_CERT` at the proxy's CA bundle; the scripts pass both into the
containers and into iSH.

## Comparing with another image

`scripts/build-image.sh --stock 3.14.10` builds the old iSH default
(Alpine 3.14) without ish-compat into `out/3.14.10-stock/`. Test it like
any other image, then compare test by test:

```
scripts/test.sh full 3.14.10-stock && scripts/sweep.sh 3.14.10-stock
scripts/compare-images.sh 3.14.10-stock 3.25.0 > comparison.md   # see docs/comparison-3.14.md
```

Older branches lack some test packages. `scripts/resolve-packages.sh`
maps renamed ones (`tests/package-renames.tsv`) and skips the rest, and
tests that need a missing program or Python module are reported as NA
(not installable) rather than as failures.

## Reading a test run

`out/<version>/report/summary.md` has the counts, the changes against the
baselines in `tests/expected/`, and the kernel-log events (missing
syscalls, illegal instructions) seen during the tests.

- `REGRESSION`: expected to pass, failed. Find out why before releasing.
- `FIXED`: expected to fail, passed. Update the baseline.
- `NEW`: a test not in the baseline yet.

After reviewing a run, `scripts/update-baseline.sh out/<v>/report/cli.tsv
tests/expected/cli.tsv` (and the same for `py` and `node`) records it.
Mark a test that passes and fails at random as `FLAKY` by hand, with a
note.

## When something breaks

Most breakage after an Alpine update falls into one of these cases.

1. The trigger printed "musl was not patched". A musl release changed the
   code `patch-libc` matches (the end of `__syscall_cp_asm`, or the
   `recvmsg` symbol). Compare `objdump -d /lib/ld-musl-i386.so.1` with
   `cp_tail` in `compat/patch-libc.c`, update the pattern, bump
   `COMPAT_VERSION`. Until then users run stock musl, which works but
   lacks the layer.
2. A program dies with SIGILL. The gap report shows
   `illegal instruction <bytes>`. Add the instruction to `emulate()` in
   `compat/ish_traps.c`, add a case to `tests/unit/sse41.c` (or a new
   unit test), and check it against the native output.
3. A program fails with ENOSYS or EINVAL. The gap report shows
   `missing syscall N`. Add an emulation in `__ish_fix`
   (`compat/ish_compat.c`) and a check in `tests/unit/ishtest.c`.
4. A failure that the layer cannot fix (wrong results with no fault, a
   crash inside iSH): note it in `docs/ish-bugs.md` and, if possible, add
   describe how to reproduce it so it can be reported upstream.

To try a change to the layer on an existing image without a full build,
`make compat` builds `compat/patch-libc`. Copy it into the image and run
it: it replaces an older layer in place.

## Performance

The layer runs in every process, so its costs multiply. Measure before
and after a change with `tests/bench/bench.c` (build it in the i386
builder container, run it in iSH on a patched rootfs). On the App Store
iSH under the Linux build, December 2026: getppid 0.5 us, clock_gettime
1.1 us, an emulated 5+ byte instruction 2 to 3 us after its first
execution, an emulated short instruction (signal path) 20 to 35 us.

The rules the code follows: nothing on the path of a successful syscall
except one table lookup; anything that would trap repeatedly is patched
once (skip table, translated instructions, prefix repairs); patched code
goes in through a page remap, never an in-place write.

## Changing the layer

- Bump `COMPAT_VERSION` in `config.env` for every change under `compat/`,
  and add a line to `CHANGELOG.md`. The daily job then releases new images.
- Bump `ISH_BLOB_VERSION` in `compat/ish_blob.h` when the header layout
  changes. `patch-libc` undoes an older layer before applying its own,
  using the header the older one wrote, so keep the fields it needs for
  undo (`orig_*`, `*_off`) at the same offsets.
- The blob runs before musl sets up TLS and must not call libc or contain
  relocations. The compat Makefile fails the build if it has any. Keep
  pointer tables out of it (use offsets or strings).
- Code in the signal handlers must not use the SSE or x87 instructions it
  emulates. `ish_traps.c` disables vectorization for that reason.

## New Alpine branch

`ALPINE_BRANCHES="latest"` follows the newest stable branch automatically.
To keep building the previous branch for a while, list it too
(`"latest v3.25"`). Then check:

- the smoke and full tests, and the gap report, for new missing syscalls
  or instructions
- `tests/packages-*.txt` for packages that were renamed or removed
  (`apk add` fails on unknown names)

## Which iSH the tests use

`ISH_COMMIT` in `config.env` is the source of the App Store release
(iSH 1.3.2, build 494, tag `builds/494`), because that is what users run.
When a new App Store version comes out, find its `builds/N` tag (the
build number is in the app's About screen and in the release notes on
ish.app), set `ISH_COMMIT` to it, run `scripts/build-ish.sh` (it fails if
a harness patch no longer applies), run the full tests, and update the
baselines and `docs/ish-bugs.md`.

The weekly CI run also tests `ISH_COMMIT_LATEST` (upstream master) as an
early warning; its failures are reported but do not fail the run. To try
it locally: `ISH_COMMIT=master scripts/test.sh smoke <version>`.

## Risks to watch

- Alpine could drop x86 (32-bit). There is no announcement as of December
  2026, but x86 is a minor architecture. Without it there is nothing to
  build from.
- musl could change `__syscall_cp_asm` or how it takes AT_SYSINFO. Both
  have been stable for over ten years. `patch-libc` refuses rather than
  guess.
- An iSH App Store update could change behaviour. The layer only acts on
  failed calls and faulting instructions, so new iSH features make it do
  less, not break.
