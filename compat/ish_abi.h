/* Shared by the layer and fix-code's stubs (K_EMU in fix-code.c). */
#ifndef ISH_ABI_H
#define ISH_ABI_H
/* eax for "emulate the instruction that follows this call" */
#define ISH_EMU_CALL 0x15c0de5e
/* the 4 bytes just before __ish_vsyscall: a stub reads them through
 * %gs:16 to know a layer that takes ISH_EMU_CALL is there (older layers,
 * other libcs and real CPUs' vDSOs have something else there). A new
 * stub ABI gets a new value. */
#define ISH_ABI_MARK 0x15c0ab01
#endif
