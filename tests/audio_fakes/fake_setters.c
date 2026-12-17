// Functions shaped like the Phoenix functions Cinder's audio hooks go on
// (native/audio_locate.calx), so tests/audio_hooks.calx can install the
// real hooks and call through them outside Discord. Built with -O0 so each
// starts with a plain frame prologue, as the hook installer expects.

#include <stdint.h>
#include <string.h>

static char last_device[2][64];
static float last_volume[3];
static uint64_t last_user;
static uint64_t last_stack;

static uint64_t keep_device(int which, const char *id, uint64_t len) {
    size_t n = len < sizeof last_device[0] - 1 ? (size_t)len : sizeof last_device[0] - 1;
    memcpy(last_device[which], id, n);
    last_device[which][n] = 0;
    return len;
}

// set_input_device and set_output_device: rdi is the engine, rsi and rdx
// the device's id as a &str.
uint64_t fake_set_input_device(uint64_t self, const char *id, uint64_t len) {
    return self + keep_device(0, id, len);
}

uint64_t fake_set_output_device(uint64_t self, const char *id, uint64_t len) {
    return self + keep_device(1, id, len);
}

// set_input_volume and set_output_volume: the engine and the volume.
uint64_t fake_set_input_volume(uint64_t self, float volume) {
    last_volume[0] = volume;
    return self;
}

uint64_t fake_set_output_volume(uint64_t self, float volume) {
    last_volume[1] = volume;
    return self;
}

// The per-user volume setter: six register arguments with the user's id in
// rdx, the volume in xmm0, and one more on the stack.
uint64_t fake_set_user_volume(uint64_t a, uint64_t b, uint64_t user, uint32_t c, uint32_t d, uint8_t e, float volume, uint64_t on_stack) {
    last_user = user;
    last_volume[2] = volume;
    last_stack = on_stack;
    return a + b + c + d + e;
}

const char *fake_device(int which) { return last_device[which]; }
float fake_volume(int which) { return last_volume[which]; }
uint64_t fake_user(void) { return last_user; }
uint64_t fake_stack(void) { return last_stack; }
