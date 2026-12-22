# Video

Video covers screen share (Go Live), cameras, encoders, decoders and codec negotiation in Phoenix. Plugins can follow streams and their stats, see which encoders and decoders Discord picked and why, catch decode errors, and change which video codecs Phoenix offers in calls. Replacing the picker is mounted by the views area. Listing sources, starting a stream with your own settings and choosing encoders are planned: their shapes are below, and they need a real stream to build and check.

| Name | Kind | Status |
| --- | --- | --- |
| `video.stats` | point | Works |
| `video.stream` | point | Works |
| `video.chains` | point | Works |
| `video.decode_error` | point | Works |
| `video.engine` | point | Works |
| `video.probe` | capability | Works |
| `video.codecs` | point | Built. The rewrite and the hook are tested, and the hook goes on and off in Phoenix. Not checked in a call yet |
| `video.picker` | point | Mounted by views. Not checked on a real picker yet |
| `video.sources` | capability | Planned |
| `video.stream.start`, `video.stream.update`, `video.stream.stop` | capabilities | Planned |
| `video.encoder`, `video.decoder` | points | Planned |

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `video.stats` | Read video stream stats and decode errors | Low |
| `video.engine` | See which media engine functions Discord calls for video | Low |
| `video.codecs` | Change which video codecs Discord offers and accepts in calls | Medium |
| `video.hardware` | Choose the video encoder and decoder, including hardware ones | Medium |
| `video.picker` | Replace Discord's screen share picker | Medium |
| `video.sources` | See your screens, windows and cameras, with thumbnails | High |
| `video.share` | Start, change and stop your screen share and camera | High |

`video.sources` and `video.share` are High because a thumbnail or a stream can show anything on screen, including private chats.

## Points

Each point's payload is one JSON object. User ids are never included.

### `video.stats`

Permission `video.stats`. Every 5 seconds, for each video stream you're watching, the receive stats Phoenix logs (target `golive_diag`, `view-diag:`). Numbers are numbers, `-` is `null`.

```json
{
  "conn": 2, "kind": "stream", "interval_ms": 5000, "ssrc": 41234, "stream": 1,
  "codec": "AV1", "decoder": "nvdec", "hw": true, "size": "1920x1080",
  "bitrate_bps": 5821000, "packets": 2410, "lost": 0, "decoded": 300, "decode_fps": 60.0,
  "rendered": 300, "render_fps": 60.0, "dropped": 0, "freezes": 0, "freeze_ms": 0,
  "pli": 0, "nack": 3, "rtx_recovered": 3, "decode_errors": 0,
  "jitter_ms": 4.1, "delay_ms": 38, "rtt_ms": 22, "total_frames_decoded": 18000, "active": true
}
```

Other fields Phoenix writes: `encoded_size`, `bytes`, `frames_received`, `keyframes`, `fast_forwarded`, `fir`, `pli_tx`, `fir_tx`, `kf_drop`, `fence_waits`, `fence_timeouts`, `fence_skips`, `fence_wait_ms_max`, `fence_wait_ms_total`, `inbound_estimate_bps`, `send_wait_ms`, `datagrams`, `send_backlog`, `would_block`, `rtcp_wait_ms`, `rtcp_datagrams`, `rx_gap_ms_max`, `read_lag_ms_max`, `total_packets`, `total_lost`, `total_freezes`, `total_freeze_ms`, `pauses`, `pause_ms`. New fields show up as Phoenix adds them.

### `video.stream`

Permission `video.stats`. A received stream's milestones.

```json
{ "event": "opened", "ssrc": 41234, "codec": "H264", "payload_type": 101 }
{ "event": "decoder", "decoder": "nvdec h264 (zero-copy)", "ssrc": 41234 }
{ "event": "first_frame", "ssrc": 41234 }
```

`opened` is the first packet of a stream, `decoder` is the decoder Phoenix opened for it, and `first_frame` is the first frame that decoded. Fields other than `event` are copied from Phoenix's log line, so more may appear.

### `video.chains`

Permission `video.stats`. The encoder order the engine tries for a codec, best first, and the decoders it has for each codec. Sent when Phoenix logs them, at start and when the GPU changes.

```json
{ "codec": "H264", "encoders": ["nvidia-vulkan", "nvidia-cuda", "vulkan-video"] }
{ "decoders": {
    "AV1":  { "hw": "VulkanVideo", "sw": "Dav1d" },
    "H265": { "hw": "VulkanVideo", "sw": null },
    "H264": { "hw": "VulkanVideo", "sw": "OpenH264Runtime" },
    "VP8":  { "hw": null, "sw": "LibvpxVp8" } } }
```

### `video.decode_error`

Permission `video.stats`. Something went wrong decoding a stream. `kind` says what:

| `kind` | When |
| --- | --- |
| `decode_errors` | A stats line counted decode errors. Has `stream`, `codec`, `decoder`, `count` |
| `hardware_failed` | Hardware decode of a stream failed. Phoenix keeps the hardware capability for other streams |
| `software_fallback` | A stream moved from a hardware to a software decoder |
| `no_decoder` | No decoder works for a stream's codec |
| `player_no_decoder` | The file player (GStreamer) found no decoder for a video attachment, not a call |

```json
{ "kind": "decode_errors", "stream": 1, "codec": "H264", "decoder": "nvdec", "count": 12 }
{ "kind": "hardware_failed", "message": "...", "cap": "...", "why": "..." }
```

`message` is Phoenix's log message, copied as it is.

### `video.engine`

Permission `video.engine`. A video method of the media engine was called. Sent on every call; `calls` counts them since start. Meant for debugging and for working out what happens when.

```json
{ "method": "codec_capabilities", "calls": 1 }
```

The methods watched are listed under [Engine methods](#engine-methods).

### `video.codecs`

Permission `video.codecs`. A filter, asked each time Phoenix sends a voice server its codec list, which happens when it connects to a call's voice server. Streams have their own voice connections, so it's probably asked again for each stream you send or watch; that hasn't been checked.

```json
{ "codecs": [
  { "name": "opus", "type": "audio", "priority": 1000, "payload_type": 120 },
  { "name": "AV1", "type": "video", "priority": 1000, "payload_type": 101, "rtx_payload_type": 102, "encode": true, "decode": true },
  { "name": "H265", "type": "video", "priority": 2000, "payload_type": 103, "rtx_payload_type": 104, "encode": true, "decode": true },
  { "name": "H264", "type": "video", "priority": 3000, "payload_type": 105, "rtx_payload_type": 106, "encode": true, "decode": true }
] }
```

Answer with the video codecs to keep, in the order to offer them:

```json
{ "codecs": [ { "name": "AV1" }, { "name": "H264", "decode": false } ] }
```

- An entry names a codec from the payload by `name` (any case), plus `payload_type` when two share a name. It can set `priority` (a whole number from 0), `encode` and `decode`. Other fields are ignored.
- A video codec left out is removed: Phoenix neither sends nor receives it.
- `decode: false` keeps the codec for sending but tells the server this client can't receive it, so people streaming to you pick another codec.
- Audio codecs always stay, first and unchanged. A plugin can't add a codec, list one twice, or change its payload types.
- No answer, an answer that changes nothing, or one that isn't a `codecs` list leaves Phoenix's text as it was.

A change applies to the next connection. One that's already open keeps its codecs, so rejoin the call or restart watching the stream.

Cinder hooks Phoenix's voice gateway send only while an enabled plugin is subscribed to `video.codecs`, and takes the hook out again when the last one unsubscribes. With no such plugin, Phoenix runs its own code unchanged. [examples/plugins/video_codec_fix](../../examples/plugins/video_codec_fix) is a plugin that uses it, with two settings: codecs not to use, and codecs not to receive.

To check the hook in a call without a plugin, two flags set rules for the whole run. They apply before any plugin's answer.

| Variable | Value |
| --- | --- |
| `CINDER_VIDEO_DROP_CODECS` | Video codecs to remove, comma separated: `H265,H264` |
| `CINDER_VIDEO_NO_DECODE` | Video codecs to mark not decodable: `H264` |

With `CINDER_VIDEO_TRACE=1`, Cinder's log shows the hook going on and off and each codec list it sees. Codec lists are written as their video codecs, with `(no decode)` on ones marked so:

```
video: video.codecs is ready, off until a plugin wants it
video: video.codecs hook on
video.codecs op 1 before: AV1,H265,H264 after: AV1,H264(no decode)
video.codecs op 1 unchanged: AV1,H265,H264
video: video.codecs hook off
```

[video-live-check.md](video-live-check.md) has the steps to check it in a real call.

### `video.picker`

Permission `video.picker`. Replaces the body of Discord's Go Live picker with a plugin's view tree. The views area mounts it on the picker view (`view.GoLivePicker/replace`), so the tree's format and the actions it can take are in [views.md](views.md) and [ui.md](ui.md). The context a plugin gets:

```json
{ "view": "discord_desktop_voice::voice::go_live::GoLivePicker", "instance": "<entity id>" }
```

Until the plugin answers, the body is empty. When it unsubscribes, Discord's own picker comes back.

Not working yet:

- A plugin can't close Discord's Go Live modal. `close_modal` closes only modals Cinder opened, so after a plugin starts a stream the modal stays open until the person closes it.
- Until `video.sources` and `video.stream.start` exist, a replacement can't list sources or start a stream.
- Whether the replaced part is the whole picker body hasn't been checked on a real picker.

## Capabilities

### `video.probe`

Permission `video.stats`. What this machine can encode and decode, from Phoenix's capability cache (`hw-caps-v1.json`) and the newest encoder and decoder lines in its log. Takes `{}`.

```json
{
  "probed": [
    { "direction": "decode", "codec": "hevc", "via": "vulkan", "hardware": false },
    { "direction": "decode", "codec": "h264", "via": "nvdec", "hardware": true }
  ],
  "encoders_found": [ { "backend": "nvidia-vulkan", "codec": "H264" } ],
  "encoder_order": { "H264": ["nvidia-vulkan", "nvidia-cuda", "vulkan-video"] },
  "decoders": { "H264": { "hw": "VulkanVideo", "sw": "OpenH264Runtime" } }
}
```

### `video.sources` (planned)

Permission `video.sources`.

```json
{ "kinds": ["screen", "window", "camera"] }
```

```json
{ "sources": [
  { "id": "screen:0", "kind": "screen", "name": "DP-1", "thumbnail": "data:image/png;base64,..." },
  { "id": "window:4194312", "kind": "window", "name": "Blender", "app_name": "blender", "pid": 31337 }
] }
```

On Wayland a window or screen can't be listed without the portal's own dialog, so sources there may come back as one `{ "id": "portal", "kind": "portal" }` entry that opens it.

What it needs: the engine's `capture_sources` call is known (see [Engine calls](#engine-calls)), but not the layout of the list it returns or what its arguments mean. Calling it from a plugin before that's known could crash Phoenix.

### `video.stream.start`, `video.stream.update`, `video.stream.stop` (planned)

Permission `video.share`. Start a stream in the current voice channel with these settings, change them while it runs, and stop it.

```json
{
  "source": "window:4194312",
  "resolution": 1080,
  "fps": 60,
  "bitrate": 8000000,
  "codec": "AV1",
  "encoder": "nvidia-vulkan",
  "audio": { "mode": "app", "pid": 31337 }
}
```

`resolution` is the height (`720`, `1080`, `1440`, or `0` for the source's own size). `bitrate`, `codec` and `encoder` are optional. `audio.mode` is `"none"`, `"app"` (needs `pid`) or `"system"`. `video.stream.update` takes any of these fields.

Quality above what the account is entitled to (Nitro, Boosts, the HD potion) isn't unlocked. A higher `resolution` or `fps` is lowered to the allowed one, and the answer says what was used.

What it needs: starting goes through Phoenix's own stream start path, which calls `prepare_stream_source` and then opens an encoder. Its argument layout is known, not what the fields are. That has to be watched in a real stream first.

### `video.encoder`, `video.decoder` (planned points)

Permission `video.hardware`. Filters over the engine's encoder order and decoder choice: a plugin gets the chain for a codec and returns it reordered or shortened, for example `["nvidia-cuda"]` to skip the Vulkan encoder, or `{ "H264": { "hw": null } }` to decode H.264 in software only.

What it needs: the encoder chain and the decoder choice are made inside `libdiscord_media_core.so`, not in Phoenix. A hook there goes in when the library loads, before the start probes, through the native area's module hooks (docs/plugins/native.md, "Media internals", has the functions found so far). The decoder choice has no function of its own to hook, so it's found from the code around its log lines.

## Native plugins

Trusted native plugins read these from the `[video]` section of the plan, through `sdk_native`. All addresses are offsets in the Phoenix binary (RVAs).

| Key | Value |
| --- | --- |
| `engine_<method>` | The Phoenix side wrapper that calls the engine's `<method>` |
| `slot_<method>` | The method's offset in the engine's function table |
| `out_<method>` | The size of the method's result in 8 byte words, when it returns through a pointer |
| `voice_send` | The call in the voice gateway send that wraps the outgoing JSON as a text message. `video.codecs` hooks it |
| `voice_alloc`, `voice_dealloc` | Phoenix's allocator, `alloc(size, align)` and `dealloc(ptr, size, align)` |

```toml
[video]
voice_send = 0x1543bbc9
voice_alloc = 0xff6ea27
voice_dealloc = 0xff6ea83
engine_codec_capabilities = 0x174d5822
slot_codec_capabilities = 0x30
out_codec_capabilities = 9
engine_capture_sources = 0x174d3639
slot_capture_sources = 0x110
```

A native plugin can hook a wrapper (`OP_HOOK` kind `FUNCTION`) to see or change a call, or replace a table slot (kind `SLOT`). The plan also installs a counting hook on each wrapper, named `video.<method>`, which is what `video.engine` reports. A native plugin that patches `voice_send` itself would fight `video.codecs`; use the point instead.

## How Phoenix does video

Mapped from Phoenix build `e1e97e733f12496139c453c9003739af10b7ee64` and `libdiscord_media_core.so` build `f25ff49e`. For the source files, view types and element ids behind each part, build the local atlas with `make atlas` (it isn't committed) and search it, for example `rg -n 'go_live|capture_picker|video_policy|video_stats|soundshare' docs/plugins/atlas/crates.md`.

### Where the code is

The media engine runs inside Phoenix's own process. Phoenix calls it through a table of function pointers, and every call goes through a small wrapper in Phoenix that catches panics. Each wrapper's panic message names its method, so Cinder finds the wrappers by those messages (`native/video_locate.calx`), reads the table slot from the wrapper's `call *slot(%reg)`, and reads the result size from `rep movsq` when the result is returned through a pointer. 245 methods are found this way in about 135 ms: 206 for the main engine table and 33 for a second one (`hw_caps_host` and a few others).

Phoenix calls the wrappers through a trait object whose method offsets equal the engine's table slots (its table starts at `0x1989da08` in this build). So a method's callers are among the `call *<slot>(%reg)` instructions with its slot (58 in the whole binary for `capture_sources`' `0x110`, not all of them through this table).

### Engine calls

Every wrapper loads `{table, ctx}` from the engine handle and makes the same kind of call:

```
ok = table[slot](ctx, &args, &result, &error)
```

`ok` is a byte. When it's false, `error` holds a 24 byte string, which the wrapper panics with. What each method passes, read from its wrapper:

| Method | Slot | `args` | `result` |
| --- | --- | --- | --- |
| `codecs` | `0x38` | nothing | a list (24 bytes: capacity, pointer, length) |
| `capture_sources` | `0x110` | two bytes, then 12 bytes the caller passes by pointer | a list |
| `prepare_stream_source` | `0x48` | three words, a byte, a word | nothing |
| `pick_display_media` | `0x148` | two 32 bit values, a byte, two words | nothing |
| `video_decoder_fallback` | `0x88` | two words | nothing |

What the fields mean, and the layout of each list's items, can only be read by watching the calls in a call or a stream.

### The picker

The Go Live modal is the view `view.GoLivePicker` (function at `0xe770143`). Its parts and their element ids:

| Part | Element ids |
| --- | --- |
| Source tabs: applications, screens, devices (cameras and capture cards) | `go-live-sources`, `go-live-source`, `go-live-tile-group` |
| System picker buttons (on Wayland, the desktop portal's dialog) | `go-live-native-screen`, `go-live-native-window`, `go-live-native-select`, `go-live-native-choose-again` |
| Channel picker and search | `go-live-channels`, `go-live-channel`, `go-live-channel-search` |
| Stream options | `go-live-options`, `go-live-options-button`, `stream-options`, `advanced-items` |
| Resolution, frame rate and preset | `frame-rate` |
| Stream audio | `stream-option-mute`, `audio-device` |
| Stream drawing | `stream-option-drawing` |
| Nitro upsell | `go-live-ribbon-text`, `go-live-ribbon-subscribe`, `go-live-quality-upsell` |
| No permission to capture (macOS) | `go-live-screen-access-settings` |
| Confirm reason | `go-live-confirm-reason` |

Engine methods behind it: `capture_sources` (lists sources), `present_capture_picker` and `pick_display_media` (the system picker), `set_capture_picker_event_sink` (its result comes back as `CapturePickerEvent` `Updated`, `Cancelled` or `Failed`), `window_for_pid`, `screen_picker_source_audio`, `prepare_stream_source`. `capture_picker_only` and `screen_restore_token` are inlined into their callers and can't be hooked as wrappers.

### Capture

- Wayland: the ScreenCast portal, with frames over PipeWire, as dmabuf when the GPU allows it and shared memory otherwise. Gamescope is a PipeWire source too.
- X11: direct grabs.
- Cameras: V4L2, or libcamera through PipeWire.
- Without `libpipewire-0.3.so.0`, portal capture and libcamera cameras are off, cameras use V4L2 and voice audio uses PulseAudio.
- Stream audio (sound share) captures one app's audio from PipeWire by its pid, or system audio. `sound_share_unavailable` and its sink report when it can't. The voice area owns the PipeWire stream hooks, so video doesn't hook `pw_stream_*`.

### Encoders

At start the engine surveys the GPU (`hardware_survey`, `video_encoder_survey`, `encoder_verdicts`) and builds an encoder chain per codec, best first, which it logs. On an NVIDIA machine every codec gets `nvidia-vulkan`, `nvidia-cuda`, `vulkan-video`. The engine also has software encoders (OpenH264, libvpx), which the logged chain doesn't list; when they're used hasn't been checked. Results are cached in `{data}/hw-caps-v1.json` (`schema` 4: `answers` with `adapter`, `capability {direction, codec, via, profile}`, `hardware`; `encoders.found` as `[backend, codec]` pairs). `wait_video_encoders` waits for the survey, and `open_local_video_encoder` opens one for a stream.

`LIBDISCORD_VIDEO_DENY_CODECS` and `LIBDISCORD_VIDEO_DENY_ENCODERS` exist, but this release build ignores them and says so in its log. Checked in the harness: the chains didn't change.

### Decoders

Per codec there's a hardware and a software decoder, which `video.chains` reports. On NVIDIA, H.264 actually opens as NVDEC. H.265 has no software decoder, so when hardware H.265 decode fails there's nothing to fall back to. H.264 software decoding runs OpenH264 in a sandboxed helper process; Phoenix downloads the library, and with nowhere to keep it, H.264 decodes only in hardware. When hardware decode of one stream fails, other streams still try hardware. `video_decoder_fallback` and `set_video_codec_error_sink` are the engine methods for this.

### Codec negotiation

1. The engine lists its codecs (`codecs`, `codec_capabilities`). `codec_capabilities` returns a 72 byte result. It isn't called at start, so it's expected when joining a call.
2. Phoenix builds op 1 `SELECT_PROTOCOL` with `d.codecs`: `[{ "name", "type", "priority", "payload_type", "rtx_payload_type", "encode", "decode" }]`, as JSON text that starts with `{"op":1,`.
3. The server answers with the codecs to use in op 4 `SESSION_DESCRIPTION` and later op 14 `SESSION_UPDATE`.

The voice gateway send is in Phoenix, not the engine, and the network area's hooks don't cover it. The send function (`0x1543b212` to `0x1543c938`) formats the outgoing payload into a string, then wraps the string as a websocket text message with one indirect call (`call *GOT`, at `0x1543bbc9`), passing the string by pointer in `rsi`. `video.codecs` hooks that call:

- **Finding it.** `native/video_send_locate.calx` finds the function that logs the voice gateway's outgoing messages, then the call by its shape: the first call after the formatter's flags store goes to the `Display` formatter, the next is a GOT call whose target is the text message constructor (checked by its bytes), with `lea ...(%rsp), %rsi` between the two. Phoenix's allocator is the `dealloc` that the function calls most, and `alloc` is the function that ends where `dealloc` starts and shares its allocator state. It prints `voice_send`, `voice_alloc` and `voice_dealloc` into the plan.
- **The patch.** The 6 byte `call *GOT` sits in one aligned 8 byte word, so it's swapped atomically for `nop; call stub` (also 6 bytes, so the return address doesn't change). The stub (`native/hook.calx`) runs `send_pre` and then Phoenix's real target. Putting the word back is just as atomic, and a thread already in the stub returns to the same place.
- **The rewrite.** `send_pre` reads the string `{capacity, pointer, length}`. Only text that starts with `{"op":1,` and is at most 64 KiB is looked at. The new text is copied into a buffer from Phoenix's own allocator, the string is pointed at it, and the old buffer is freed with Phoenix's `dealloc`, so Phoenix frees the new one normally. If allocation fails, the original text is sent.
- **The code.** `native/video_codecs.calx` (the JSON rules, pure), `native/video_send.calx` (the hook), `native/video_core.c` (the hook's state and the atomic patch).

### Settings and Nitro

The picker offers stream mode presets (Screenshare, Gaming, Custom), screen resolution and frame rate. Higher quality is gated by the premium features `STREAM_MID_QUALITY` and `STREAM_HIGH_QUALITY` (Nitro), the server Boost perk for stream quality, and the one-time HD streaming potion. Without them, the picker shows the SD and HD upsell. Other video settings: automatic quality, HDR, and upscaling of received streams. Where Phoenix checks the gate hasn't been located. Cinder doesn't lift these gates.

### Lifecycle

1. Open the picker and pick a source.
2. Starting runs `prepare_stream_source` on the engine to set up capture, then `open_local_video_encoder` opens an encoder.
3. The engine reports `EngineEvent::OwnVideoCapturing`, `LocalVideo`, and for viewers `RemoteVideo`, `FirstFrame` and `VideoSurface`. Viewers log the stream opening, its decoder and its first frame (`video.stream`), then stats every 5 seconds (`video.stats`).
4. Stopping, or the source going away, gives `EngineEvent::VideoSourceEnded` (cameras: `VideoSourceEnd::CameraFailed`, `CameraOpenFailed`).

### Engine methods

The plan hooks these (where Phoenix has a wrapper for them), and `video.engine` reports their calls:

- Codecs and hardware: `codec_capabilities`, `codecs`, `hardware_caps`, `hardware_survey`, `hw_caps_host`, `encoder_verdicts`, `video_encoder_survey`, `wait_video_encoders`, `wait_video_encoders_then`, `wait_video_decoders`, `video_decoder_fallback`, `set_video_codec_error_sink`, `set_vmaf_on_gpu`, `recent_gpu_class_changes`, `gpu_stats`
- Capture and the picker: `supports_desktop_capture`, `capture_sources`, `pick_display_media`, `present_capture_picker`, `set_capture_picker_event_sink`, `window_for_pid`, `screen_picker_source_audio`, `prepare_stream_source`
- Cameras: `set_camera_overrides`, `set_camera_shutter_changed`
- Streams and stats: `connect`, `open_local_video_encoder`, `pipeline_stats`, `set_video_background_stall_sink`
- Sound share: `sound_share_unavailable`, `set_sound_share_unavailable_sink`

The full list is `video_methods()` in `native/video_locate.calx`.

## Tracing

With `CINDER_VIDEO_TRACE=1`, every video event is also written to Cinder's log as `video event <point> <json>`, with no plugin needed. Engine calls are written for their first three calls only. The `video.codecs` hook writes the lines shown under [`video.codecs`](#videocodecs).

## What's checked

The test instance must never join voice or start a call or a stream, so anything that only happens there is checked by the steps in [video-live-check.md](video-live-check.md).

Checked:

- The `[video]` plan keys, including `voice_send`, `voice_alloc` and `voice_dealloc`, are found in this build, and `voice_alloc` is the same function the menu area found as Phoenix's allocator.
- The rewrite rules, the flags, and the plugin's answers (`make test-video`).
- The patch, stub, rewrite and unpatch, run end to end on generated machine code with the same call shape, including the allocator swap (`native/video_send.calx` tests).
- The plugin turning the hook on and off through its settings, in the real plugin host (`tests/video_e2e.calx`).
- In the harness: Phoenix starts with Cinder and no video plugin, with no video hook going in; and with `video_codec_fix` on, the hook goes in at start and Phoenix keeps running.

Not checked yet:

- That every op 1 passes through `voice_send` as one string, that the server accepts the rewritten list, and that senders then pick another codec. This needs a real call.
- The harness test account stops at an access screen after it connects, so Phoenix past that screen hasn't been checked with the hook in.
- `video.picker` on a real Go Live picker.
- The layout of `codec_capabilities`' 72 byte result, and what the `args` fields of the [engine calls](#engine-calls) mean.
- `video.sources`, `video.stream.*`, `video.encoder` and `video.decoder`, which aren't built.
- `video.stream`, `video.decode_error` and live `video.stats` events. They're tested on log lines copied from a real session, not on a live stream.

## Mac to Linux playback (CIN-4)

Streams from a Mac don't play right on Linux. The old Vencord fix marked H.264 decode off in the codec list, so the Mac sent another codec instead. `video.codecs` is the same lever, and `video_codec_fix` with **Don't receive: H.264** is that fix. To find out which codec fails and check the fix, follow [video-live-check.md](video-live-check.md). If every codec fails, it isn't negotiation, and the next place to look is `video_decoder_fallback`.

## Platforms

Linux x86-64 is tested in calls. On macOS (Apple silicon) every `[video]` key is found in Phoenix 2.0.101989 and the hooks run, but `video.codecs` hasn't been checked in a real call. There, the voice gateway hook goes in once at start-up and does nothing until a plugin or a flag wants it, since a single ARM64 call can't reach Cinder's code from the middle of Phoenix. Windows has no `[video]` keys yet. The patch helper the call site's swap goes through (native/native_plugins_rt.c) already has a Windows branch (`VirtualProtect`), not yet run. The log watcher looks for Phoenix's data folder in `LIBDISCORD_DATA_DIR`, then `%APPDATA%\discord\phoenix` on Windows and `~/Library/Application Support/discord/phoenix` on macOS, then `$XDG_CONFIG_HOME/discord/phoenix` or `~/.config/discord/phoenix`. The Windows and macOS paths are unverified.
