/* For native/app_test.calx only: what native/preload.c gives libcinder.so,
 * which the app area's modules call and a test binary otherwise lacks. */
#include <stdint.h>

void *cinder_ptr(uint64_t addr) { return (void *)(uintptr_t)addr; }
