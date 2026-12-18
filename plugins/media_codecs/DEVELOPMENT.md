# Media Codecs

## Dependencies

- Linux.
- FFmpeg 4 or later (libavcodec), which most desktops have already. For AAC, libfdk-aac works instead when there's no FFmpeg with an AAC decoder, but it mixes surround sound down to stereo.
- GStreamer's base plugins, which Discord needs anyway.
- For H.265, `h265parse` from GStreamer's bad plugins (gst-plugins-bad).

## Limits

- Discord's built-in web view (CEF) looks for gst-libav's file on disk, so AAC audio in video it plays still needs gst-libav.
- When GStreamer has gst-libav's `avdec_aac`, the plugin leaves AAC to it. When it has a hardware H.265 decoder Discord uses, the plugin leaves H.265 to it, and Discord picks a working Vulkan decoder before the plugin's.
- H.265 on the CPU uses up to 8 threads and more power than a hardware decoder. 4:2:2 and 4:4:4 color is averaged down to 4:2:0.
- Turning it off takes effect when Discord restarts, since GStreamer keeps the decoders until then.

## How it works

Discord's video player decodes AAC only with `avdec_aac` from a GStreamer plugin named `libav`, or `fdkaacdec` from one named `fdkaac`. It decodes H.265 only with the hardware decoders it knows by name: `vah265dec`, `nvh265dec`, `nvh265sldec`, `vulkanh265dec`, `v4l2slh265dec` and `vaapih265dec`. It checks an element's name, its plugin's name, its class and the formats it takes, not the file it came from.

When Discord starts GStreamer, the plugin registers an `avdec_aac` in a plugin named `libav` (`aac.c`) and a `v4l2slh265dec` in a plugin named `v4l2codecs` (`h265.c`), each only when GStreamer has nothing that does its job. They open libavcodec, or libfdk-aac, at that point, so the plugin loads on a system without them. H.265 pictures come out as NV12, or as P010 for 10-bit and 12-bit video.

It logs a line per decoder to `~/.cache/cinder/native.log` when GStreamer starts: what it decodes with, or why it didn't register.

## Installing

This folder is the plugin's source: `plugin.toml`, `plugin.calx` and the C files. Building it needs GStreamer's development headers (gst-plugins-base). From the repository's root:

```sh
make build/plugins/media_codecs.so
cp plugins/media_codecs/plugin.toml ~/.config/cinder/plugins/media_codecs.toml
cp build/plugins/media_codecs.so ~/.config/cinder/plugins/media_codecs.so
cinder --enable media_codecs
```

`cinder-dev` can't build it yet, since it links the C part as an archive. The `[build]` table in `plugin.toml` says how the store builds it.

`make test-media-codecs` tests it without Discord. It needs ffmpeg with libx265, and GStreamer's base, good and bad plugins and tools.
