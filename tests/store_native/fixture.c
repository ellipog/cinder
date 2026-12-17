// The C half of tests/store_native: the store builds it with zlib's
// pkg-config flags into libstore_fixture.a, which plugin.calx links.
#include <stdint.h>
#include <zlib.h>

static const char text[] = "built with zlib " ZLIB_VERSION;

uint64_t store_fixture_text(void) {
    return (uint64_t)(uintptr_t)text;
}

uint64_t store_fixture_len(void) {
    return sizeof text - 1;
}
