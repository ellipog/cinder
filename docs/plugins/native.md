# Native plugins

A native plugin is a Calx shared library that Cinder loads into Discord Phoenix. It can find any function in Phoenix or in a library Phoenix loads, hook it, call it, and read and write memory. Nothing stands between it and Discord, so only install native plugins whose authors you trust.

The SDK is [sdk_native.calx](../../sdk_native.calx). The loader is [native/native_plugins.calx](../../native/native_plugins.calx), with a small C part in [native/native_plugins_rt.c](../../native/native_plugins_rt.c). [examples/plugins/engine_probe](../../examples/plugins/engine_probe) is a full plugin.

| Part | Status |
| --- | --- |
| Loading, load order, `after` | Works, checked in Discord |
| Locating by string, by reference and by `Location` path | Works, checked in Discord |
| Locating by callers, calls and byte pattern | Unit level only |
| Function hooks with before and after, changing a result | Works, checked in Discord |
| Call site and pointer slot hooks, replace, `call_original`, unhook | Unit tests (`hooks`) |
| `on_module`, hooking a library as it loads | Works, checked in Discord |
| `post_main` | Built, not yet run in Discord |
| Bus: offers, capabilities, permissions | Built, not yet run from a plugin |
| Crash guard | The crash mark is tested outside Discord; turning a plugin off after two bad starts isn't yet checked across restarts |
| Turning off and on from the Plugins page | Built, not yet run in Discord |
| Dev mode | Built, not yet run in Discord |
| The store: admin-only publish, server build, install, update, remove | Works against a local registry (`make test-registry`) |
| Windows, macOS, arm64 | Not built yet (see [Platforms](#platforms)) |

## Installing

A native plugin is two files in `~/.config/cinder/plugins/`: its manifest `<Name>.toml` and its library beside it, `<Name>.so` (`.dll` on Windows, `.dylib` on macOS). It's off until it's turned on, and both ways of turning it on ask first:

- the Plugins page
- `cinder --enable <Name>` in a terminal, or `cinder --enable <Name> --trust-native` without one

It starts with Discord. `cinder --disable <Name>` turns it off from the next start; the Plugins page turns it off at once.

The Plugins page marks native plugins, and both prompts show the `native.code` line: "Run outside the sandbox, with Discord's full access to your account and computer" (high risk). Every native plugin has it, and a manifest can't list it.

## The store

The store takes a native plugin only from its admin: `cinder publish` signs it with the admin key, not `author.key`, and the server refuses one signed by any other key. The server builds it from source for linux-x86_64 (see [Build table](#build-table)), and the admin reviews the source and build log before approving it. The index lists each build's platform, size and SHA-256. `cinder store install <name>` checks the download against them and writes `<name>.so` and `<name>.toml`, off, and `store update` and `store remove` work as for other plugins. On a platform it wasn't built for, Discover leaves it out and `store install` refuses it.

```sh
cinder publish path/to/my_plugin     # signed with ~/.config/cinder/admin.key
cinder admin pending
cinder admin log ID
cinder admin approve ID
```

Outside the store, share the library and its manifest directly.

## Manifest

An ABI 3 manifest ([host.md](host.md)) with `trust = "native"`:

```toml
name = "engine_probe"
version = "1.0.0"
description = "Logs Discord's calls into its media engine."
authors = ["Cinder"]
abi = 3
trust = "native"
# Optional: plugins this one loads after, when they're installed too.
after = ["other_plugin"]
```

Plugins load by name, except that one loads after the plugins its `after` names. With a cycle, the first by name goes first. Load order is also hook order: before and after callbacks run in the order the plugins hooked.

`points`, `provides` and `permissions` mean the same as for WebAssembly plugins when the plugin uses the bus.

### Build table

A plugin with C code for the store says how to build it in a `[build]` table, which only `trust = "native"` manifests may have:

```toml
[build]
c = ["codecs.c", "aac.c"]
link = "media_codecs"
pkg_config = ["gstreamer-audio-1.0"]
```

| Key | Is |
| --- | --- |
| `c` | 1 to 32 C files, as paths from the plugin's folder (letters, digits, `.`, `_`, `-`, at most 4 folders deep), each ending in `.c`. Headers they include go in the source too |
| `link` | The name in the plugin's `@link("...")`: the C files are archived as `lib<link>.a` |
| `pkg_config` | Optional, up to 8 pkg-config packages whose `--cflags` the C files are compiled with |

The server compiles each file with `clang -std=c11 -O2 -fPIC -Wall`, then builds the plugin with `calx build --cdylib --release --cpu x86-64 -L` on the archive's folder. Only compile flags come from pkg-config, so the C code opens the libraries it calls with `dlopen`. The same build by hand:

```sh
clang -std=c11 -O2 -fPIC -Wall $(pkg-config --cflags gstreamer-audio-1.0) -c codecs.c -o /tmp/lib/codecs.o
ar rcs /tmp/lib/libmedia_codecs.a /tmp/lib/codecs.o
calx build --cdylib --release --cpu x86-64 -L /tmp/lib -o media_codecs.so plugin.calx
```

## Building

A native plugin imports `sdk_native`, which imports Cinder's `native/` modules, so it builds from the repository root and its module name is its path from there:

```calx
module examples.plugins.engine_probe.plugin
```

```sh
# The examples
make build/plugins/engine_probe.so
# Any plugin
calx build --cdylib --release -o build/plugins/my_plugin.so path/to/my_plugin/plugin.calx
# Dev mode: rebuilds and reloads it in Discord as you edit
cinder-dev path/to/my_plugin
```

## Entry points

```calx
import sdk_native.{Api}

@export_c("cinder_native_v1", on_panic: -1)
fn start(table: u64) -> i32 {
    let api = match Api.from(table) {
        ok(a) => a,
        err(_) => return -1,
    }
    api.log("started on build {api.build_id()}")
    return 0
}

/// Optional. Called when the plugin is turned off.
@export_c("cinder_native_stop", on_panic: 0)
fn stop() -> i32 {
    return 0
}
```

- `cinder_native_v1` runs once, on Discord's start thread, after Cinder's own hooks are in and before Discord's `main`. Return fast: start a thread for anything slow, such as locating. Anything but 0 means it failed, and its hooks come off.
- Cinder runs the library's `calx_init` first, and points its `calx_on_panic` at the loader. A panic in the plugin stops the plugin, not Discord: its hooks come off and the Plugins page shows the error. Give every exported callback an `on_panic` value that means "carry on" (`GO_ON` for hooks).
- `Api.from` fails when the Cinder running is older than the SDK the plugin was built with. The table's first word is its version (`API_VERSION`, now 1), and later versions only add words.
- `Api` is one word. Copy it anywhere, including into memory a callback reads.

## The API

### Finding things

`Api.base()` is where Phoenix's executable is loaded. Cinder's plan already holds many addresses as offsets from it:

```calx
// The plan's [video] table: Phoenix's wrapper for an engine method.
if let f = api.plan_address("video", "engine_supports_video") {
    api.log("supports_video's wrapper is at 0x{f:x}")
}
```

`api.plan()` gives the whole plan and `api.plan_path()` its file. [video.md](video.md) lists the `[video]` keys.

For anything else, a `Locator` reads the file of Phoenix or one of its libraries:

```calx
var loc = Locator.main(api)                                   // Phoenix
var core = try Locator.loaded(api, "libdiscord_media_core.so") // a loaded library
```

| Finder | Gives |
| --- | --- |
| `strings(text)` | Each copy of `text` in read-only data |
| `refs(addr)` | The instructions that use `addr` |
| `function(addr)` | The function holding `addr`: start and end |
| `functions_using(text)` | The functions that use the string `text` |
| `functions_at(path)` | The functions whose panic `Location` names a source file ending in `path` |
| `functions_at_line(path, line, col)` | The same for one `path:line:col` |
| `callers(f)` | The `call` and tail `jmp` instructions that reach `f` |
| `calls_in(f)` | Each call `f` makes: the instruction and what it calls (0 through a register) |
| `find(pattern)` | Where a byte pattern is in code, such as `"48 8B 05 ?? ?? ?? ?? C3"` |

Reading Phoenix's file takes a few seconds and a few hundred MB, so locate on a thread of your own, then `loc.close()` to free it. Keep what you found with `loc.keep(key, addr)`. The next start of the same build finds it with `loc.cached(key)` without opening the file. The cache is per plugin, per image and per build, in the plugin's cache folder (`api.cache_dir()`), and a rebuilt plugin starts over.

```calx
fn wrapper(loc: mut Locator, name: String) -> u64 ! String {
    let key = "engine_{name}"
    if let at = loc.cached(key.copy()) {
        return at
    }
    for s in try loc.strings("the engine library's {name} panicked: ") {
        // Rust keeps a panic text's length in the byte before it, and the
        // code loads that byte's address.
        for r in try loc.refs(s - 1) {
            if let f = try loc.function(r) {
                // A long function is a caller the wrapper was inlined into.
                if f.1 - f.0 <= 1024 {
                    try loc.keep(key, f.0)
                    return f.0
                }
            }
        }
    }
    return 0
}
```

`make atlas` builds a local map of Phoenix (strings, source files, functions) in docs/plugins/atlas/, and `build/phx BINARY at PATH` lists the functions for a `Location` path in any ELF file, such as the media library. Neither goes into the repository.

### Hooks

```calx
var h = Hooks.new()
h.before = callback(my_before)
h.after = callback(my_after)
h.user = state_address
let hook = try api.hook(target, h)
// later
_ = api.unhook(hook)
```

| Kind | Hooks |
| --- | --- |
| `api.hook(f, h)` | The function starting at `f`, for every caller |
| `api.hook_call(site, h)` | One `call rel32` or `call [rip+x]` instruction: only that caller |
| `api.hook_slot(slot, h)` | A function pointer, such as a vtable entry: calls through it |

Each callback is `extern "C" fn(ctx: u64, entry: u64, phase: u64) -> i32`, exported with `@export_c` and wrapped with `callback(...)`. `Call.of(ctx, entry)` reads the call:

| `Call` | |
| --- | --- |
| `arg(i)`, `set_arg(i, v)` | Integer or pointer argument `i`, counting only those |
| `float_arg(i)`, `set_float_arg(i, v)` | Floating point argument `i` (0 to 7) |
| `ret()`, `set_ret(v)`, `ret2()`, `set_ret2(v)` | The return registers, in after callbacks and after `call_original` |
| `float_ret()`, `set_float_ret(v)` | The floating point return register |
| `user()` | The hook's `user` word |
| `target()`, `original()`, `caller()` | The hooked address, what calling the original calls, the return address |
| `call_original()` | Runs the original with the arguments as they are now. For replace callbacks |

How a hooked call runs:

1. Every plugin's `before`, in load order. One that sets the return value and gives `SKIP` answers the call: nothing after it in this list runs, nor the original.
2. The first `replace`, if any plugin set one, instead of the original. It can call `call_original()` and change what that gave.
3. Otherwise the original.
4. Every plugin's `after`, in load order, which can read and change the return value.

Up to 16 hooks share one target, across all plugins and Cinder's own hooks. A plugin can't take another's hook off. When something else hooked the same function first (Cinder's own video hooks do), the plugin's hook goes in front of it and both run.

Callbacks run on whatever thread called the hooked function, often Discord's main thread or the media engine's threads. Keep them short, never block, and don't take locks the hooked code might hold. Keep a callback's state in memory it reaches through `user`, since the callback can't take Calx closures.

Arguments and results are registers, not types. Rust doesn't promise its layouts, so read what the compiled code does (`build/phx BINARY dis ADDR`) before trusting a field. A `bool` result is only the low byte of `rax`, and the rest of the register is whatever was there:

```calx
@export_c("my_after", on_panic: 0)
fn my_after(ctx: u64, entry: u64, phase: u64) -> i32 {
    _ = phase
    let c = Call.of(ctx, entry)
    if (c.ret() & 0xFF) == 1 {
        c.set_ret(c.ret() & ~0xFF) // answer false
    }
    return GO_ON
}
```

`Hooks.stack_args` is how many stack argument words the original takes past the registers (Cinder copies at least 8). A function hooked with more must say so in its first hook.

### Calling Phoenix

```calx
let n = api.call(f, [arg0, arg1])

var a = Args.new(api.abi())
a.int(self_ptr)
a.float(1.5)
api.call_with(f, mut a)
let r = a.ret()
```

`call` takes integer and pointer arguments and gives the first return register. `call_with` places integers, floats and stack arguments by the calling convention, and gives `ret`, `ret2` and `float_ret`. Memory Phoenix will free must come from Discord's own allocator, not libc's ([video.md](video.md) names it for this build).

### Libraries that load later

```calx
@export_c("my_loaded", on_panic: 0)
fn loaded(data: u64, base: u64, path_ptr: u64, path_len: u64) -> i32 {
    let path = rust_str(path_ptr, path_len)
    // HookIt is a Task of the plugin's that locates and hooks.
    _ = unsafe { Thread.spawn(HookIt { table: data, base: base, path: path }) }
    return 0
}

_ = api.on_module("libdiscord_media_core.so", watcher(loaded), api.table)
```

The watcher runs if the library is already loaded, and each time it loads, after it's relocated and before its constructors run, so hooks are in before its code does anything. It runs with the dynamic loader's lock held: start a thread and return, and don't load libraries from it. `api.loaded(file)` gives a loaded library's start and end.

### Discord's main thread

```calx
@export_c("my_job", on_panic: 0)
fn on_main(data: u64, app: u64) -> i32 {
    // `app` is 0 for now.
    _ = app
    let api = Api { table: data }
    api.log("on the main thread")
    return 0
}

if not api.post_main(job(on_main), api.table) {
    api.log("no dispatcher in this build")
}
```

GPUI state is only safe to touch on the main thread. `post_main` queues the job on GPUI's dispatcher, which the plan locates (`[dispatch]`). `api.gpui()` gives Discord's GPUI and Mana builders from the plan, as Cinder's own UI uses them ([native/discord.calx](../../native/discord.calx)).

### Memory

| Function | |
| --- | --- |
| `read_u64`, `read_u32`, `read_u8`, `read_f64`, `read_bytes(addr, n)` | Plain reads |
| `write_u64(addr, v)`, `write_at(addr, bytes)` | Plain writes |
| `safe_read(addr, n)`, `readable(addr, n)` | Reads that give none instead of faulting, for pointers you aren't sure of |
| `patch_code(addr, bytes)` | Writes up to 4096 bytes over code or read-only data under the lock every patch in Cinder takes, then gives each page the protection it had |

Rust values, as Phoenix's compiler laid them out. The checks fail closed when a value doesn't fit:

| Function | |
| --- | --- |
| `rust_str(ptr, len)` | A `&str` or `&[u8]` |
| `rust_vec(addr)`, `RustVec.item(i, size)` | A `Vec<T>`: pointer, length, capacity, and element addresses |
| `rust_string(addr)` | A `String` |
| `arc_data(inner, align)`, `arc_counts(inner)` | What an `Arc<T>` or `Rc<T>` points at, and its counts |
| `option_ptr(addr)` | An `Option` of a reference, `Box`, `Arc` or `NonNull` |
| `option_word(addr)` | An `Option<u64>` with its tag in the first word |

### The bus

A native plugin can offer points and capabilities to WebAssembly plugins, so they can use what it found:

```calx
@export_c("tuner_preset", on_panic: 1)
fn preset(data: u64, caller_ptr: u64, caller_len: u64, json_ptr: u64, json_len: u64, out: u64) -> i32 {
    _ = data
    let caller = rust_str(caller_ptr, caller_len)
    let json = rust_str(json_ptr, json_len)
    answer(out, "\{\"caller\": \"{caller}\", \"bytes\": {json.len()}\}")
    return 0
}

_ = api.provide("nvenc_tuner.preset", "plugins.nvenc_tuner", capability(preset), 0)
_ = api.offer("nvenc_tuner.encoded", "plugins.nvenc_tuner")
if api.wants("nvenc_tuner.encoded") {
    api.emit("nvenc_tuner.encoded", "\{\"frames\": 1\}")
}
```

| `Api` | |
| --- | --- |
| `offer(point, permission)` | Declares a point plugins can subscribe to with `permission` ("" for any) |
| `emit(point, json)` | Tells subscribers, without waiting |
| `filter(point, json)` | Runs `json` through subscribers: what they made of it, or none if one dropped it. Waits up to 50 ms each |
| `wants(point)` | Whether anyone subscribed: check before building JSON |
| `provide(name, permission, f, data)` | A capability; `f` runs on the calling plugin's worker thread and answers with `answer(out, json)` |
| `call_capability(name, json)` | Calls a capability as Cinder |
| `add_permission(name, description, risk)` | Adds a permission with the line users see and `RISK_LOW`, `RISK_MEDIUM` or `RISK_HIGH` |

`plugins.<Plugin>` is the usual permission for what a plugin offers: users see "Use what the plugin <Plugin> offers other plugins".

### Other

| `Api` | |
| --- | --- |
| `log(text)` | A line in Cinder's log (`~/.cache/cinder/native.log`), after the plugin's name. In dev mode also in the dev log |
| `build_id()` | Phoenix's GNU build id |
| `name()`, `library()`, `exe()` | The plugin's name, its library file, Phoenix's executable |
| `cache_dir()`, `data_dir()` | The plugin's own folders for cached results and for its data |
| `abi()` | The calling convention (`ABI_SYSV_X64` now) |

## Safety and lifecycle

### Crash guard

Cinder counts a bad start for a native plugin when Discord crashed in the plugin's code (its signal handler sees the fault inside the plugin's library), or when Discord didn't stay up for 20 seconds after the plugin started. After two bad starts in a row the plugin is turned off, and the Plugins page shows why. An early crash also counts against Cinder's own start guard, so turning the plugin off gives Cinder its tries back.

A start that didn't stay up isn't counted when the inspector or a dev build was turning on during it, or when the plugin already stayed up with the same library on this Discord build. The log names the cause instead. A crash in the plugin's own code always counts.

The marks are in `~/.cache/cinder/native/`: `<Name>.pending` while a start isn't settled, `<Name>.crashed` after a crash in its code, `<Name>.bad` with the count, `<Name>.good` with the library and build of its last start that stayed up, and `<Name>.off` with the reason it was turned off. Turning the plugin on again clears `.off`.

The crash handler goes in 3 seconds after start, in front of Discord's own. It only writes the mark and hands the crash on: Discord still crashes as it would have.

### Turning off and on

Turning a native plugin off takes its hooks off at once and calls its `cinder_native_stop`. Calls already inside a hook finish normally. The library stays loaded until Discord restarts, since code in it may still be running. Turning it on again takes a restart, and the Plugins page says so.

A plugin should stop its threads in `cinder_native_stop`, and every callback should check its own state before doing work, since a thread may still be inside one.

### Dev mode

`cinder-dev FOLDER` on a folder whose `plugin.toml` says `trust = "native"` builds `plugin.so` with `--cdylib` and stages it ([devtools.md](devtools.md)). Cinder copies each build to `~/.cache/cinder/native/dev/<Name>.<generation>.so`, stops the copy that was running, and starts the new one, without asking. `api.log` lines also go to the dev log, which `cinder-dev` prints. Each reload leaves the old library loaded until Discord restarts.

## Worked example: engine_probe

[examples/plugins/engine_probe](../../examples/plugins/engine_probe) watches Phoenix call its media engine. It shows the two ways to find a function without a plan entry: by a string, and by a `Location` path.

**By a string.** Phoenix calls the engine through a small wrapper per method, and each wrapper loads a panic text naming its method. `wrapper()` above finds it, and the plugin hooks nine of them with a before callback that logs the first three calls' arguments and an after callback that logs the result:

```
engine_probe: supports_video call 1: rdi=7effbc0b2de0 rsi=557adcad0270 rdx=0 rcx=0
engine_probe: watching 9 engine methods
```

It changes one result. `supports_video_background_filter` returns a `bool`, and the after callback clears the low byte of `rax`:

```
engine_probe: supports_video_background_filter answered true, changed to false
```

Settings > Voice & Video then shows no Video Background choices under the camera preview, where it shows them without the plugin.

**By a `Location` path.** The engine's own library, `libdiscord_media_core.so`, loads about a second after Discord starts. The plugin watches for it with `on_module`, and from a thread finds the functions whose panic locations name `video-encoders/src/probe.rs`, which test each encoder:

```calx
var loc = Locator.at(api, "media_core", path, base)
let found = try loc.functions_at("video-encoders/src/probe.rs")
loc.close()
for f in found {
    var h = Hooks.new()
    h.before = callback(before)
    h.after = callback(after)
    h.user = watch(api, "probe.rs fn 0x{f - base:x}")
    _ = try api.hook(f, h)
}
```

```
engine_probe: watching 5 of 5 functions in video-encoders/src/probe.rs
engine_probe: video-encoders/src/probe.rs fn 0x5102ab7 call 1: rdi=7eff84fec9c0 rsi=7effbc16b780 rdx=1d rcx=0
```

The hooks are in before the engine runs its probes, so every probe call is seen.

To try it:

```sh
make build/plugins/engine_probe.so
cp examples/plugins/engine_probe/plugin.toml ~/.config/cinder/plugins/engine_probe.toml
cp build/plugins/engine_probe.so ~/.config/cinder/plugins/engine_probe.so
cinder --enable engine_probe
```

Then restart Discord and read `~/.cache/cinder/native.log`.

## Media internals

Where Phoenix picks its video encoders and decoders, and where a native plugin hooks to change that. Mapped from Phoenix 2.0.101652 (build `e1e97e73`) and `libdiscord_media_core.so` build `f25ff49e`, on Linux with an NVIDIA GPU. [video.md](video.md) has the Phoenix side: the engine method wrappers, encoder chains, decoders, codec negotiation and the plan for Mac to Linux playback (CIN-4).

### Two layers

- **Phoenix** asks and decides. It calls the engine through its wrappers: at start `hw_caps_host`, `hardware_caps`, `encoder_verdicts`, `wait_video_encoders_then`, `supports_video`, `supports_desktop_capture`, `recent_gpu_class_changes` and `hardware_survey`, among others. It chooses which codecs to offer in a call, in the voice gateway message ([video.md](video.md#codec-negotiation)). A hook here changes what Phoenix believes the engine can do.
- **The media engine** (`libdiscord_media_core.so`, in Discord's own process) probes the hardware, keeps a chain of encoders per codec, opens them, and picks a decoder per stream. A hook here changes what actually encodes and decodes.

### Encoders

The engine tests its encoders in `video-encoders/src/probe.rs` (5 functions): one runs once per encoder in each chain, others try HEVC and AV1 and probe decoders. On NVIDIA every codec gets the chain `nvidia-vulkan`, `nvidia-cuda`, `vulkan-video`. The engine loads NVIDIA's libraries itself (`libnvidia-encode.so.1`, `libcuda.so.1`, `libnvcuvid.so.1`) and libva for Intel and AMD.

Functions by `Location` path in the media library, as `Locator.functions_at` finds them (`build/phx BINARY at PATH` lists them):

| Path ends with | Functions | What's there |
| --- | --- | --- |
| `video-encoders/src/probe.rs` | 5 | Encoder and decoder probes; hooked by engine_probe |
| `nvidia-hardware-video/src/native/load_preset.rs` | 2 | NVENC preset loading |
| `nvidia-hardware-video/src/native/config.rs` | 2 | NVENC encoder configuration |
| `nvidia-hardware-video/src/native/encoder.rs` | 1 | NVENC encoder |
| `nvidia-hardware-video/src/native/library.rs` | 2 | Loading `libnvidia-encode.so.1` |
| `nvidia-hardware-video/src/impls/cuda/encoder.rs` | 8 | The `nvidia-cuda` encoder |
| `nvidia-hardware-video/src/impls/vulkan/encoder.rs` | 9 | The `nvidia-vulkan` encoder |
| `nvidia-hardware-video/src/impls/core/encoder/session.rs` | 14 | An NVENC session |
| `nvidia-hardware-video/src/decode/session.rs` | 8 | An NVDEC session |
| `system-video-coding/src/nvdec_decode.rs` | 1 | NVDEC decoding |
| `video-codec-probe/src/runner.rs` | 2 | The codec probe runner |

`video-codec/src/decoder_select.rs` and `decoder_chain.rs`, where the decoder per stream is chosen, have no panic locations, so they're found by the strings they log instead (`functions_using`).

### A better NVENC encoder

Three places to hook, from the most stable:

1. **NVIDIA's own API.** The engine gets NVENC's function table from `NvEncodeAPICreateInstance` in `libnvidia-encode.so.1`. That API is public and stable (NVIDIA's Video Codec SDK, `nvEncodeAPI.h`). Watch for the library with `on_module`, and from a thread get the function's address with `dlopen("libnvidia-encode.so.1", RTLD_NOLOAD)` and `dlsym` (locators don't read a library's exports yet). Hook it, and in its after callback hook the table's `nvEncInitializeEncoder` and `nvEncReconfigureEncoder` slots with `hook_slot`. Their arguments are NVIDIA's documented structs (`NV_ENC_INITIALIZE_PARAMS`, `NV_ENC_CONFIG`), so a plugin can set the preset, tuning, rate control, lookahead and adaptive quantization, the same on every Discord build. The engine's start probes may open a session before the thread hooks it; the encoder a stream uses opens later.
2. **The engine's preset and config** (`load_preset.rs`, `config.rs` above), to change what the engine asks for before NVENC sees it. These change with Discord's builds; key them by build with `keep`.
3. **The chain.** Hooking the per-encoder probe in `probe.rs` to fail a backend drops it from the chain, for example to skip `nvidia-vulkan` and use `nvidia-cuda`. `video.encoder` ([video.md](video.md)) will offer this to WebAssembly plugins.

Not yet tried: these need a real stream, which the test setup doesn't start.

### Decoding streams from a Mac

On Linux, H.265 has no software decoder, H.264 decodes in software only when Discord could keep OpenH264, and hardware decode can fail per stream ([video.md](video.md#decoders)). A native plugin can:

- Change negotiation so the Mac sends a codec Linux decodes: the voice gateway hook in [video.md](video.md#codec-negotiation), which `video.codecs` will offer.
- Hook the NVDEC session (`decode/session.rs`, `nvdec_decode.rs`) or `cuvidCreateDecoder` in `libnvcuvid.so.1` to see why a stream fails, and change the surface format or decoder settings.
- Replace the decoder: hook where `decoder_select.rs` picks one and hand the stream to a decoder of the plugin's own, such as a software H.265 decoder.

Which of these fixes the Mac streams isn't known yet. The first step is CIN-4's: a trace of a Mac stream on Linux.

## Platforms

Only Linux x86-64 is built and tested. The ABI has room for the others: `Api.abi()` names the calling convention (`ABI_SYSV_X64`, `ABI_WIN64`, `ABI_AAPCS64`), and `Call.arg` and `Args` place arguments by it, so plugin code reading arguments is the same on each. What's missing:

- Windows: loading with `LoadLibrary` (`CLibrary` does it), a vectored exception handler for the crash guard, `VirtualProtect` in the hook writer, and `ReadProcessMemory` in `safe_read`. The patch helper `patch_code` goes through (native/native_plugins_rt.c) has a `VirtualProtect` branch that hasn't been run.
- macOS: dyld's image callbacks for `on_module`, and the same crash handler as Linux.
- arm64: the hook writer, and the Win64 and AAPCS64 stubs for plugins, which aren't written. Until then a native plugin's hook fails with a message there.

Locators read ELF, PE and Mach-O through the same `Image` (native/elf.calx), but finding functions by `Location` and references is x86-64 only.
