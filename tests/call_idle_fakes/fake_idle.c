// A function shaped like the one Discord's idle-call manager asks
// (native/call_idle_locate.calx), so tests/call_idle_hooks.calx can install
// the real hook on it and call through it outside Discord. Built with -O0 so
// it starts with a plain frame prologue, as the hook installer expects.

#include <stdint.h>

// Option<ChannelId>: the tag in rax, the channel in rdx.
typedef struct {
    uint64_t tag;
    uint64_t channel;
} OptionChannel;

static uint64_t alone_in;
static uint64_t checks;

void fake_set_alone(uint64_t channel) {
    alone_in = channel;
}

uint64_t fake_checks(void) {
    return checks;
}

// alone_in(client, only: &Option<ChannelId>, caller: &Location):
// Some(channel) when you're alone in a call, and `only` is none or names
// that call.
__attribute__((noinline)) OptionChannel fake_alone_in(void *client, const OptionChannel *only, const void *caller) {
    (void)client;
    (void)caller;
    OptionChannel out = {0, 0};
    checks++;
    if (alone_in != 0 && (only->tag == 0 || only->channel == alone_in)) {
        out.tag = 1;
        out.channel = alone_in;
    }
    return out;
}

// What Discord's callers do with it: test the tag, then use rdx.
uint64_t fake_leaves(uint64_t only_tag, uint64_t only_id, uint64_t *channel) {
    static char client[64];
    static const char caller[24];
    OptionChannel only = {only_tag, only_id};
    OptionChannel r = fake_alone_in(client, &only, caller);
    *channel = r.channel;
    return r.tag == 1 ? 1 : 0;
}
