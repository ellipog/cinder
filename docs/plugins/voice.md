# Voice

Voice covers voice messages and Discord's audio engine. Plugins can record from the microphone, play the recording back, and send it as a Discord voice message. They can follow the devices and volumes Discord sets, raise a person's volume past Discord's limit, watch how loud the microphone and Discord's sound are, and scale either one. Native plugins can also filter the microphone's sound and what Discord plays, buffer by buffer.

| Name | Kind | Status |
| --- | --- | --- |
| `voice.recorder.start`, `.stop`, `.cancel`, `.status`, `.preview`, `.preview_stop`, `.discard` | capabilities | Works on Linux. Windows is written but untested. macOS isn't done |
| `voice.message.send` | capability | Works against a local fake Discord, through media's `files.upload`. Not yet sent to the real one |
| `voice.recording` | point | Works |
| `audio.device`, `audio.volume` | points | Works. Checked in Discord at start-up |
| `audio.user_volume` | point | The hook installs in Discord. Its calls need a voice call to check |
| `audio.levels` | point | Works on test streams. Discord opens no sound stream outside a call |
| `audio.state` | capability | Works. Checked in Discord |
| `audio.gain.set` | capability | Works on test streams. Not checked in a call |
| `audio.user_volume.boost` | capability | Works on a copy of Discord's setter. Not checked in a call |
| Native filters | C functions in libcinder.so | Works on test streams. Not checked in a call |
| `calls.idle_disconnect` | point | The hook installs in Discord. Keeping a call needs a call to check |
| Choosing devices, mute, deafen | | Not offered, see [What isn't offered](#what-isnt-offered) |

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `voice.record` | Record from your microphone, and play recordings back | High |
| `voice.send` | Send voice messages from your account | High |
| `audio.levels` | See how loud your microphone and Discord's sound are | Medium |
| `audio.devices` | See which microphone and speakers Discord uses | Medium |
| `audio.volume` | Change Discord's volume and people's volume, including past the usual limit | Medium |
| `calls.stay` | Keep you in a call when Discord would leave it because you're alone | Medium |

A recording can hold anything said near the computer, and a voice message is sent as you, so both are High. `calls.stay` is Medium because your microphone stays live in a call you might have forgotten, for whoever joins it later.

## Voice messages

### How recording works

- Cinder records on its own thread in Discord's process. It opens the microphone itself, with PulseAudio's simple API, which PipeWire's PulseAudio server also answers. It doesn't use Discord's engine for this (see [Discord's own voice messages](#discords-own-voice-messages)).
- The microphone is open only while recording, and the speaker only while a preview plays.
- The sound is encoded as it comes in: Ogg Opus, 48 kHz, mono, 32 kb/s, 20 ms frames. A long recording is never kept as raw samples.
- The waveform has one byte per 100 ms, the loudest frame in it, scaled so the loudest bar is 255. Past 25.6 seconds it keeps 256 bars, spread over the whole clip.
- A recording stops by itself at 20 minutes, or at `max_secs`.
- A preview plays the Ogg Opus file that will be sent, decoded, on the default speaker.
- The clip is kept in memory only, and is gone when Discord quits.

There is one recorder for all plugins. A recording belongs to the plugin that started it: only that plugin can stop it, play it, send it or delete it, and another plugin's calls fail with `another plugin is using the recorder`. Another plugin can start a new recording once nothing is recording or playing, which drops the old clip. When the plugin that owns a recording stops or crashes, Cinder stops the recording within a second, so the microphone doesn't stay on, and drops its clip.

### Capabilities

Each needs `voice.record`, takes a JSON object, and answers with the recorder's [status](#status).

| Capability | Takes | Does |
| --- | --- | --- |
| `voice.recorder.start` | `{"device": "", "max_secs": 1200}`, both optional | Starts recording. `device` is a PulseAudio source name, empty for the default. `max_secs` is 1 to 1200. Drops a clip that wasn't sent |
| `voice.recorder.stop` | `{}` | Stops recording and keeps the clip, or stops a preview |
| `voice.recorder.cancel` | `{}` | Stops and drops everything, and frees the recorder for other plugins |
| `voice.recorder.status` | `{}` | Gives the status |
| `voice.recorder.preview` | `{}` | Plays the clip |
| `voice.recorder.preview_stop` | `{}` | Stops playing |
| `voice.recorder.discard` | `{}` | Drops the clip, and frees the recorder for other plugins |

Errors: `already recording`, `not recording`, `still recording`, `nothing recorded`, `another plugin is using the recorder`, `the recorder isn't running`, `the recorder didn't answer`, and the sound server's own message when the microphone or speaker can't open.

### Status

```json
{
  "state": "recording",
  "elapsed_ms": 2400,
  "level": 0.08,
  "has_clip": false,
  "duration_secs": 0.0,
  "waveform": "",
  "position_ms": 0,
  "reason": "",
  "error": "",
  "plugin": "voice_messages"
}
```

| Field | Meaning |
| --- | --- |
| `state` | `idle`, `recording` or `playing` |
| `elapsed_ms` | Recorded so far, or the clip's length |
| `level` | The microphone's loudness just now, 0 to 1 |
| `has_clip` | A finished clip is waiting to be sent |
| `duration_secs` | The clip's length |
| `waveform` | The clip's waveform, base64, as Discord takes it |
| `position_ms` | How far a preview has played |
| `reason` | Why it changed: empty for progress, `stopped`, `limit`, `error`, `canceled` or `played` |
| `error` | What went wrong, when `reason` is `error` |
| `plugin` | The plugin the recording belongs to, empty when none |

### `voice.recording`

A point, permission `voice.record`. The status as it changes: on every change, and every 100 ms while recording or playing.

Every plugin subscribed to it gets every recording's status, including other plugins' recordings, with their level and waveform. `plugin` says whose it is.

### `voice.message.send`

Permission `voice.send`. Sends the calling plugin's clip to a channel as a voice message.

```json
{ "channel_id": "1100000000000000001", "reply_to": "1100000000000000002" }
```

`reply_to` is optional. Cinder calls media's [`files.upload`](media.md#filesupload) with the clip as one file, `voice-message.ogg` (`audio/ogg`) with its `duration_secs` and `waveform`, `flags: 8192` and empty `content`. The answer is what `files.upload` answers, and its errors start with `upload failed: `. The plugin doesn't need `files.upload` itself.

The clip is dropped once it's sent, and kept when sending fails, so the plugin can try again.

A plugin has 2 seconds to answer a click ([ui.md](ui.md)), and sending a long clip can take longer. Send from a timer, as the example does, and show the result with `ui.update` or a toast.

### Example

[examples/plugins/voice_messages](../../examples/plugins/voice_messages) adds a record button to the message box:

```toml
abi = 3
permissions = ["ui.mount", "ui.toast", "voice.record", "voice.send"]
points = ["ui.composer_button", "voice.recording"]
```

| Step | Buttons (`icon_button` at `ui.composer_button`) |
| --- | --- |
| Idle | `Microphone`: record |
| Recording | `EndCall`: cancel; `Microphone`: stop, with the time so far in its tooltip |
| Recorded | `EndCall`: delete; `Headphones`: play it back; `Waveform`: send |
| Sending | `Waveform`: busy |

A click calls the matching `voice.recorder.*` capability and answers with the new buttons. `voice.recording` events move the buttons on: the timer once a second, `limit` to the recorded step, `error` to a toast. Send sets a 10 ms timer, and the timer calls `voice.message.send`.

## Audio engine

### Points

`audio.device`, permission `audio.devices`. Discord set the microphone or speaker its engine uses. `id` is the sound server's name for it.

```json
{ "direction": "input", "id": "alsa_input.usb-Example_Microphone-00.mono-fallback" }
```

`audio.volume`, permission `audio.volume`. Discord set its input or output volume, as the slider gives it (100 is unchanged).

```json
{ "direction": "output", "volume": 100.0 }
```

When its engine starts, Discord sets both volumes and the input device it remembers. In the test instance it set no output device, which leaves the system's default.

`audio.user_volume`, permission `audio.volume`. Discord set a person's volume, from the slider in their menu. `volume` is what the slider asked for, `applied` what Cinder passed on after a boost.

```json
{ "user_id": "1100000000000000005", "volume": 50.0, "applied": 150.0 }
```

`audio.levels`, permission `audio.levels`. The loudness of the last buffer each way, as root mean square from 0 to 1, ten times a second while sound is moving. `input` is the microphone before Discord's processing (noise suppression, echo cancellation, its gain) and after Cinder's gain and filters. `output` is everything Discord plays, after it mixed every voice and sound.

```json
{ "input": 0.12, "output": 0.03 }
```

### Capabilities

`audio.state`, permission `audio.devices`. Takes `{}`.

```json
{
  "input": { "device": "alsa_input.usb-Example_Microphone-00.mono-fallback", "volume": 100.0, "gain": 1.0, "level": 0.0 },
  "output": { "device": "", "volume": 100.0, "gain": 1.0, "level": 0.0 },
  "boosts": [ { "user_id": "1100000000000000005", "factor": 3.0 } ],
  "streams": [ { "backend": "pipewire", "direction": "input", "format": "f32", "channels": 1, "rate": 48000, "buffers": 5120 } ],
  "tap": true
}
```

- `device` is empty and `volume` is `null` until Discord sets them.
- `streams` are the sound streams Discord's engine has open. `backend` is `pipewire` or `pulse`, `format` is `s16`, `f32` or `other`.
- `tap` is whether Cinder could patch the engine's sound calls. Without it, levels, gains and filters do nothing.

`audio.gain.set`, permission `audio.volume`. Scales the microphone before Discord's processing, or everything Discord plays. Answers `audio.state`.

```json
{ "direction": "input", "factor": 1.5 }
```

`factor` is 0 to 4 (4 is +12 dB), and 1 is unchanged. Samples past full scale are clipped. There is one gain each way for all plugins, the last one set wins, and it isn't kept when Discord restarts.

`audio.user_volume.boost`, permission `audio.volume`. Multiplies the volume Discord sets for one person. With the slider at 200% and a factor of 2, the engine is asked for 400%. Answers `audio.state`.

```json
{ "user_id": "1100000000000000005", "factor": 2.0 }
```

`factor` is 0 to 4, and 1 removes the boost. It takes effect the next time Discord sets that person's volume: when the slider moves, or when Discord sets it again on joining a call. Boosts aren't kept when Discord restarts.

### Native filters

libcinder.so exports these C functions. A native plugin finds them with `dlsym(RTLD_DEFAULT, "cinder_audio_add_filter")`.

```c
/* Changes `frames` interleaved float samples of `channels` channels in place, -1 to 1. */
typedef void (*cinder_audio_filter_fn)(void *ctx, int32_t direction, float *samples,
                                       uint32_t frames, uint32_t channels, uint32_t rate);

int32_t cinder_audio_add_filter(int32_t direction, cinder_audio_filter_fn fn, void *ctx); /* slot, or -1 */
void cinder_audio_remove_filter(int32_t direction, int32_t slot);
void cinder_audio_set_gain(int32_t direction, float factor);  /* what audio.gain.set sets */
float cinder_audio_gain(int32_t direction);
float cinder_audio_level(int32_t direction);                   /* what audio.levels reports */
```

`direction` is 0 for the microphone and 1 for what Discord plays.

- A filter runs on the sound server's real-time thread. It must not lock, allocate, wait or log.
- Each direction takes 16 filters. They run in slot order, after the gain, and the result is clipped to -1..1.
- 16-bit streams are turned into floats for the filters and back.
- A buffer the sound server maps read-only is only measured. PulseAudio's microphone buffers are filtered through a copy.
- After `cinder_audio_remove_filter` returns, the filter can still be running for the buffer in flight. Free its `ctx` a little later (100 ms is plenty), not right away.

WebAssembly plugins don't get filters: a sound buffer can't wait for a plugin's queue. They get the levels and the gain.

### What isn't offered

- **Choosing Discord's devices.** Plugins see the devices (`audio.device`, `audio.state`) but can't change them. Discord's engine panics on a device id it doesn't know, and the device list (`devices`) returns through a structure that isn't mapped. A voice message plugin can record from another microphone by passing `device` to `voice.recorder.start`.
- **Mute and deafen.** Discord sends these to the engine as requests on the voice connection, which exists only during a call, and their layout isn't mapped. `set_sound_deafen` (below) sits with the soundboard's methods. What it does hasn't been checked, and it isn't hooked.
- **Voice states** (who is in a channel, muted, deafened) come from Discord's gateway as `VOICE_STATE_UPDATE` dispatches. The network area's `gateway.receive` point carries them ([network.md](network.md)).

## Calls

When you've been the only one in a DM or group DM call for 3 minutes, Discord leaves the call for you and posts "It appears you've been by yourself in this call for more than 3 minutes...". Discord's own client does this, not the server, so Cinder can stop it.

### `calls.idle_disconnect`

A filter, permission `calls.stay`. Discord found you alone in the call in `channel_id` and will leave it once the timer runs out. Drop it to keep the call going. Keep it, or answer too late, and Discord goes on as usual.

```json
{ "channel_id": "1100000000000000001" }
```

Discord asks when the call changes (someone leaves, you join), and again when its timer fires, so a plugin gets this a few times per call. A dropped one tells Discord you aren't alone: it doesn't start the timer, stops one it started, and doesn't leave when a timer fires. The call then stays until you leave it, as it would with someone else in it. [Keep Calls Going](../../plugins/keep_calls) drops every one.

Server voice channels have no such rule. A server's AFK timeout, which moves you to its AFK channel, is the server's setting and isn't offered.

## Native plugins

Trusted native plugins read these from the `[audio]` section of the plan through `sdk_native`. Addresses are offsets in the Phoenix binary.

| Key | Value |
| --- | --- |
| `engine_set_input_device`, `engine_set_output_device` | Phoenix's wrappers. `rdi` is the engine (`&{table, instance}`), `rsi` and `rdx` the device id as UTF-8 and its length |
| `engine_set_input_volume`, `engine_set_output_volume` | Phoenix's wrappers. `rdi` is the engine, `xmm0` the volume as an `f32` |
| `user_volume` | The per-user volume setter. `rdx` is the user's id, `xmm0` the volume as an `f32`, and it takes one argument on the stack. The other arguments aren't mapped |
| `call_idle` | The function Discord's idle-call manager asks which call you're alone in. `rdi` is the client, `rsi` points at an `Option<ChannelId>`, `rdx` at the caller's `Location`. It gives `Some(channel)` in `rax` (1) and `rdx` when you're alone in a private call |

```toml
[audio]
engine_set_input_device = 0x174d469e
engine_set_output_device = 0x174d4eeb
engine_set_input_volume = 0x174d478d
engine_set_output_volume = 0x174d4fda
user_volume = 0xe6fe9c4
call_idle = 0x15dbb410
```

The plan hooks each one: `audio.set_input_device`, `audio.set_output_device`, `audio.set_input_volume` and `audio.set_output_volume`, and `audio.user_volume` with `stack_args = 1`. These hooks are what the audio points report and how the boost changes `xmm0`. `calls.idle` hooks `call_idle`, and sets `rax` to 0 after it when a plugin drops `calls.idle_disconnect`.

## How Phoenix does audio

Mapped from Phoenix 2.0.101652, build `e1e97e733f12496139c453c9003739af10b7ee64`.

### The engine

The media engine runs in Phoenix's process, and Phoenix calls it through a table of functions, each through a small wrapper that Cinder finds by its panic text ([video.md](video.md#where-the-code-is) has how). The audio methods, with their wrapper and their offset in the table:

| Method | Wrapper | Slot | What it's for |
| --- | --- | --- | --- |
| `set_input_device`, `set_output_device` | `0x174d469e`, `0x174d4eeb` | `0x1b8`, `0x1c0` | Hooked |
| `set_input_volume`, `set_output_volume` | `0x174d478d`, `0x174d4fda` | `0x418`, `0x200` | Hooked |
| `devices`, `input_device`, `output_device` | `0x174de3e4`, `0x174d261f`, `0x174d2e90` | `0x190`, `0x1f0`, `0x1f8` | The device list and the current devices |
| `try_set_output_device`, `set_devices_changed`, `device_os_volume` | `0x174d847f`, `0x174d6544`, `0x174d4003` | `0x1c8`, `0x1a0`, `0x5d8` | |
| `supports_voice_recording`, `start_voice_recording`, `start_withdrawable_voice_recording`, `stop_voice_recording` | `0x174da34c`, `0x174d8379`, `0x174ddb75`, `0x174d7677` | `0x3f8`, `0x400`, `0x408`, `0x410` | Discord's own voice messages |
| `set_krisp_suppression_level`, `set_skip_noise_cancellation_if_muted` | `0x174dbabd`, `0x174de01b` | `0x4a8`, `0x5a0` | Noise suppression |
| `set_echo_reference_mode`, `set_bypass_system_processing` | `0x174d972e`, `0x174dc200` | `0x5c0`, `0x428` | Echo cancellation, the system's own processing |
| `set_sidechain_compression`, `set_voice_monitor` | `0x174dabff`, `0x174d51a7` | `0x208`, `0x518` | |
| `set_hardware_mute_sink`, `set_input_detected_sink` | `0x174d885c`, `0x174d9816` | `0x548`, `0x550` | Where the engine reports a hardware mute and detected input |
| `set_audio_output_buffer_duration_ms` | `0x174ddd64` | `0x438` | |
| `local_sounds`, `file_sounds`, `set_sound_deafen` | `0x12559dff`, `0x12559b53`, `0x1255a478` | `0x40`, `0x48`, `0x50` | The soundboard, in the second table |

Run `make atlas` for every method, or `phx BINARY plan` for what the locators find.

### Sound in and out

The engine library, `libdiscord_media_core.so`, plays and records with PipeWire's `pw_stream`, which it looks up with `dlsym`, or with PulseAudio's `pa_stream`, which it imports. Cinder's tap (native/audio_core.c) patches `dlopen` so it sees the library load, then points those lookups and imports in that library alone at its own wrappers. In the test instance it patched 12 imports. Every buffer then passes through Cinder's gain, filters and level meter.

Without a sound server the engine says no audio backend is available and runs without devices.

### Per-user volume

The volume slider in a person's menu has a change handler (`user_volume.rs`, line 68) that reads the slider, turns its position into a volume, and calls the setter at `0xe6fe9c4` directly. Cinder finds the handler by that panic location and takes its first direct call.

### Discord's own voice messages

Phoenix has its own voice message recorder in the engine (`start_voice_recording` and the methods beside it). It's shown only when the engine's `supports_voice_recording` is true and the `VoiceMessageRecording` experiment is on, which the function at `0x164ec6c0` checks. Cinder doesn't turn it on: Discord's button sends through Discord's own path, which can't be tested without sending, and the recorder methods' arguments aren't mapped. Cinder records itself instead.

### Leaving a call you're alone in

libdiscord's `CallIdleManager` (`client/src/ops/calls.rs`) does it, in Phoenix's own process:

| Function | What it does |
| --- | --- |
| `0x165b9500` | The idle-call check. Asks `0x15dbb410` whether you're alone in a private call, passing a `Location` at `calls.rs:606`, then whether the `CallIdleManager` config turns the manager off. Gives `Some(channel)` or none |
| `0x15dbb410` | Hooked. Finds your own voice state and its channel. The channel's type must be 1 (DM), 3 (group DM) or 18, and it must have at most one person in it. Server voice channels are type 2, so they never count |
| `0x165b9790` | Runs on each call update (dispatch kind `0x28`). Asks the check with no channel, then starts the timer (`0x165b97c0`) or stops it (`0x165b9600`) |
| `0x166e80f0` | Runs when you join. Asks the check with the joined channel and restarts the timer |
| `0x165b97c0` | Starts the timer: a 180 second sleep on the client's clock (`0x16743a10`), then `0x162ef1e0` |
| `0x162ef1e0` | The timer firing. Asks the check again; if it still gives a channel, calls `0x16448d20` with the reason `call_idle_disconnect`, which leaves the call and posts `BOT_CALL_IDLE_DISCONNECT_2` |

Cinder hooks `0x15dbb410`, not the check: the Windows and macOS builds have no separate check, because the compiler copied it into its three callers. Each of them still calls one function that finds the call you're alone in. Only the idle-call manager calls it, and it gives `Option<ChannelId>` in `rax` and `rdx` (`x0` and `x1` on arm64), so `rax` 0 makes every caller act as if you weren't alone.

The locator finds the code that loads the text "CallIdleManager" with its length, 15, in the third argument register (`rdx`, or `r8` on Windows). The call just before that is the function, if that call was passed a `Location` in `client/src/ops/calls.rs` (with `\` in the path on Windows). Every caller must name the same function. In Phoenix 2.0.101652:

| Build | Function | Its callers |
| --- | --- | --- |
| Linux x86-64 | `0x15dbb410` | `0x165b9500`, through a pointer slot |
| Windows x86-64 | `0x14c110ac0` | `0x14c494410`, `0x14c735480`, `0x14c86d1b0` |
| macOS x86-64 | `0x10b437d20` | `0x10bc13660`, `0x10bc13760`, `0x10bcf42e0` |
| macOS arm64 | `0x10ac6bf04` | `0x10aeda5ec`, `0x10b074af0`, `0x10b142a28` |

`phx BINARY plan` finds the first three. The arm64 address was read by hand: the steps decoder reads x86-64 only, so on arm64 the plan says the check isn't located yet.

A server's AFK move is separate: `ops-voice/src/guild_afk_timeout.rs` moves you to the server's AFK channel after the server's AFK timeout, timed by whether you're idle, not by whether you're alone.

## Testing

`make test-voice` (part of `make test`) runs:

- the unit tests in native/voice_encode.calx, voice_device.calx, voice_record.calx, voice.calx, audio.calx and audio_locate.calx, and in the example plugin;
- tests/audio_tap.calx: the tap over fake PipeWire and PulseAudio libraries and a fake engine, loaded before and after the tap starts. It checks the gain, filters, read-only buffers, PulseAudio's peek, begin_write and write paths, and stream tracking;
- tests/audio_hooks.calx: the real hooks installed over functions with Phoenix's calling conventions. It checks that every call returns as before, the events, `audio.state`, and a boost that changes `xmm0` and keeps the stack argument;
- tests/voice_e2e.calx: the example plugin in the real plugin host, with media's `files.upload` against a local fake Discord. It records, previews, sends and cancels, and the uploaded file must pass ffprobe and decode with ffmpeg.

`make test-voice-capture` records through the PulseAudio API from a private PipeWire server that holds only a test tone, so it never opens your microphone. It needs `pipewire`, so it isn't part of `make test`.

`make test-keep-calls` (part of `make test`) runs:

- the unit tests in native/call_idle.calx and call_idle_locate.calx, and in plugins/keep_calls. The locator's tests use the instructions of the Linux, Windows and Intel macOS builds;
- tests/call_idle_hooks.calx: the real hook installed over a function shaped like `0x15dbb410`, called as Discord's callers call it. Stand-in plugins keep the call, let it go, or don't answer. It checks that Discord's check still runs, that the plugin gets the channel, and that it isn't asked when you aren't alone;
- tests/keep_calls_e2e.calx: Keep Calls Going in the real plugin host, answering the check while it runs and not after it stops.

## What's checked in Discord, and what needs a call

Checked in a test instance of Phoenix 2.0.101652:

- the five audio hooks install with the rest of the plan;
- the tap patches the engine as it loads;
- when the engine starts, Discord's calls to `set_input_device`, `set_input_volume` and `set_output_volume` reach `audio.device` and `audio.volume` in a WebAssembly plugin, and show in `audio.state`.

Not checked in Discord yet:

- the record button in the message box, and recording from Discord's process: the test account can't get past Discord's access screen, and the test instance has no sound server;
- sending to the real Discord. It's checked only against the fake.

These need a voice call, which the test instance never joins:

- `audio.user_volume` and the boost: that moving the slider calls `0xe6fe9c4` with the user in `rdx` and the volume in `xmm0`, and whether the engine clamps a boosted volume;
- `audio.levels`, the gain and filters on the engine's real streams, and which backend and format those streams use;
- device and volume changes during a call, and mute and deafen;
- `calls.idle_disconnect`: that Discord stays in a call you're alone in past 3 minutes. The locator finds `0x15dbb410` in Phoenix 2.0.101652.

## Platforms

- **Linux x86-64:** everything above.
- **Windows:** the recorder's waveIn and waveOut code is written but untested. The tap, the `[audio]` locators and the hooks are Linux only, so the audio points, gain, boost, filters and `calls.idle_disconnect` do nothing there yet. The idle-call locator already finds `call_idle` in the Windows x86-64 build; the hook needs Cinder's Windows hook stub, which must keep `rax` and `rdx` after the call where the Linux stub does.
- **macOS:** the recorder isn't done. AudioQueue only calls back, and a callback can't reach Calx state until `std.memory.Global` is in the installed Calx. There is no tap. The idle-call locator finds `call_idle` in the Intel build. Apple silicon needs the arm64 decoder, and a hook stub that keeps `x0` and `x1` where the Linux stub keeps `rax` and `rdx`.

## Limits

- One recording at a time, across all plugins.
- 20 minutes per recording.
- The gain and the boosts are shared by all plugins and aren't kept across restarts. A plugin sets them again when it starts.
