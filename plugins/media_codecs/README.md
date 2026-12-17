# media_codecs

A native plugin that plays the AAC audio and the H.265 video in videos when the system's GStreamer can't decode them, by decoding them with the system's FFmpeg (libavcodec).

- Phoenix decodes a video's AAC audio only with `avdec_aac` from a plugin named `libav` or `fdkaacdec` from a plugin named `fdkaac`. Without gst-libav it plays those videos muted.
- Phoenix decodes H.265 only with the hardware decoders it knows by name: `vah265dec`, `nvh265dec`, `nvh265sldec`, `vulkanh265dec`, `v4l2slh265dec` and `vaapih265dec`, each from its own plugin. Without one, H.265 videos don't play.
- When Phoenix starts GStreamer, this registers an `avdec_aac` in a plugin named `libav` (`aac.c`), unless GStreamer has one. It decodes with libavcodec, or with libfdk-aac when there's no libavcodec with an AAC decoder. With libfdk-aac, surround sound is mixed down to stereo.
- It also registers a `v4l2slh265dec` in a plugin named `v4l2codecs` (`h265.c`), unless GStreamer has one of the decoders above other than `vulkanh265dec`. It decodes on the CPU with libavcodec's `hevc` decoder, to NV12 for 8-bit video and P010 for 10-bit and 12-bit video. Phoenix ranks a working `vulkanh265dec` above it.
- It opens the libraries when GStreamer starts, so the plugin loads without them.

It writes a line per decoder to `~/.cache/cinder/native.log` when GStreamer starts: what it decodes with, or why it didn't register.

It needs:

- libavcodec from FFmpeg 4 or later (or libfdk-aac, for AAC only)
- GStreamer's base plugins, which Phoenix needs anyway
- `h265parse` from GStreamer's bad plugins, for H.265

Building it needs GStreamer's development headers (gst-plugins-base).

```sh
make build/plugins/media_codecs.so
cp plugins/media_codecs/plugin.toml ~/.config/cinder/plugins/media_codecs.toml
cp build/plugins/media_codecs.so ~/.config/cinder/plugins/media_codecs.so
cinder --enable media_codecs
```

`cinder-dev` can't build it yet, since it links the C part as an archive. The `[build]` table in `plugin.toml` says how the store builds it.

`make test-media-codecs` tests it without Discord. It needs ffmpeg with libx265, and GStreamer's base, good and bad plugins and tools.
