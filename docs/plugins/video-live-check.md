# Checking video in a real call

These checks need a real voice call, and for the last one a Mac streaming to you, so the test harness can't run them. Do them in order: each one adds a single change to the one before. [Roll back](#roll-back) is at the end.

## Before you start

1. Build Cinder and the example plugin:

   ```sh
   make build/native/libcinder.so build/video_codec_fix.wasm
   ```

2. Start Phoenix with Cinder as you usually do, with `CINDER_VIDEO_TRACE=1` added to its environment.
3. Follow Cinder's log, which is `~/.cache/cinder/native.log` unless `CINDER_LOG` says otherwise:

   ```sh
   tail -f ~/.cache/cinder/native.log | grep --line-buffered video
   ```

4. Have a second person or device in a voice channel with you, sharing their screen.

The codec lists below are examples. Yours depend on your GPU.

## 1. No plugin: nothing changes

With `video_codec_fix` off and no `CINDER_VIDEO_*` flags other than the trace:

| When | The log shows |
| --- | --- |
| Phoenix starts | `video: video.codecs is ready, off until a plugin wants it` and no `hook on` line |
| You join the voice channel | no `video.codecs op 1` line |

The call and watching the stream work as they do without Cinder.

## 2. A flag, no plugin

Restart Phoenix with `CINDER_VIDEO_NO_DECODE=H264` added.

| When | The log shows |
| --- | --- |
| Phoenix starts | `video: video.codecs hook on`, then `video: codec flags drop [] no decode [H264]` |
| You join the voice channel | `video.codecs op 1 before: AV1,H265,H264 after: AV1,H265,H264(no decode)` |
| You watch the stream | `video event video.stream {"event":"opened",...}` with a `codec` other than `H264` |

Also note:

- Whether voice connects. If it doesn't, the server didn't accept the changed list: roll back and send the log.
- Whether watching the stream gives a second `op 1` line. If it does, streams send their own codec list too.
- No `op 1` line at all when you join means op 1 doesn't go through the hooked call. Send the log.

## 3. The plugin

Restart Phoenix without the flag. Install the plugin:

```sh
mkdir -p ~/.config/cinder/plugins
cp examples/plugins/video_codec_fix/plugin.toml ~/.config/cinder/plugins/video_codec_fix.toml
cp build/video_codec_fix.wasm ~/.config/cinder/plugins/video_codec_fix.wasm
```

Turn it on in Cinder's plugin settings, or add `video_codec_fix = true` under `[plugins]` in `~/.config/cinder/native.toml` and restart Phoenix. It needs the `video.codecs` permission.

| When | The log shows |
| --- | --- |
| It's on, with no codec picked | no `hook on` line |
| You pick **Don't receive: H.264** in its settings | `video: video.codecs hook on` |
| You join the voice channel | `video.codecs op 1 before: AV1,H265,H264 after: AV1,H265,H264(no decode)`, and the plugin's log (`~/.cache/cinder/plugins/video_codec_fix.log`) shows `advertising {"codecs":[...]}` |
| You clear the setting | `video: video.codecs hook off` |
| You join again | no `op 1` line |

Then pick **Don't use: H.265** instead and join again. The `after:` list should leave H.265 out.

## 4. A Mac's stream (CIN-4)

With the plugin off, have the Mac share its screen and watch it. Note from the log:

- `video.stream` `opened`: the `codec`;
- `video.stream` `decoder`: the decoder Phoenix opened;
- `video event video.stats`: `decode_errors` and `freezes`;
- any `video.decode_error` events.

Then turn the plugin on with **Don't receive: H.264**, leave the call, and join and watch again. The `opened` codec should no longer be `H264`, a `first_frame` event should follow, and `decode_errors` should stay at 0. If the Mac then sends H.265 and that fails too, add H.265 to the setting. If every codec fails, it isn't codec negotiation; send the log.

## Roll back

| What's on | How to turn it off |
| --- | --- |
| The plugin | Clear its settings or turn it off. The log shows `hook off` at once. Leave and rejoin the call |
| A flag | Unset `CINDER_VIDEO_DROP_CODECS` and `CINDER_VIDEO_NO_DECODE`, then restart Phoenix |
| Cinder | Start Phoenix without Cinder |

If Phoenix crashes or a call won't connect with the hook on, keep `~/.cache/cinder/native.log` and Phoenix's own log from that run, then start without the flag or the plugin.

## What to send back

For each check, the `video` lines from Cinder's log, and whether voice connected and the stream played.
