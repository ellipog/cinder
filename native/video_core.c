/* Video's state cell, for the op 1 hook (native/video_send.calx).
 *
 * Calx has no global variables yet (std.memory.Global isn't in the
 * installed nightly) and the bus's watch handlers can't capture, so the
 * hook's address lives here. Its code patch goes through libcinder's one
 * patch helper, cinder_native_patch in native/native_plugins_rt.c. */
#include <stdatomic.h>
#include <stdint.h>

static _Atomic uint64_t hook;

void cinder_video_set_hook(uint64_t at) { atomic_store_explicit(&hook, at, memory_order_release); }

uint64_t cinder_video_hook(void) { return atomic_load_explicit(&hook, memory_order_acquire); }

void *cinder_video_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
