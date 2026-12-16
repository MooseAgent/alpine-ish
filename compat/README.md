# ish-compat

The compatibility layer and the tool that puts it into musl's libc. See
`docs/design.md` for how it works.

| file | contents |
|---|---|
| `entry.s` | blob header and entry shim (runs before musl) |
| `ish_vsyscall.s` | syscall trampoline, cancellable-syscall return hook, raw syscall, signal restorer |
| `ish_compat.c` | `__ish_fix`: emulation of failed syscalls |
| `ish_traps.c`, `ish_traps_s.s` | SIGILL instruction emulation and the SIGSEGV gs-prefix repair |
| `blob_extra.c` | recvmsg wrapper and the few libc string functions the blob needs |
| `blob.ld` | links the blob as one relocation-free image |
| `ish_blob.h` | blob header layout, shared with patch-libc |
| `patch-libc.c` | patches, checks and undoes the libc file |
| `apk/` | APKBUILD, trigger and install scripts of the ish-compat package |

Build: `make` in an Alpine x86 environment (`gcc musl-dev make
binutils`), or `make compat` from the repository root (Docker).

    patch-libc [--check | --undo] [--no-verify] [FILE]   # default /lib/ld-musl-i386.so.1
