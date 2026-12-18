## When a video won't play

- **Picture but no sound:** If Discord can't decode AAC audio, the plugin uses a decoder on your computer.
- **H.265 video won't start:** If Discord can't use a hardware decoder, the plugin plays the video on your CPU. This can use more battery.

## Requirements

On Linux, use FFmpeg 4 or newer. H.265 also needs the GStreamer parser from **gst-plugins-bad**. Videos inside Discord's embedded browser may still need **gst-libav** for sound.

The plugin installs nothing system-wide. Restart Discord after turning it off to unload the decoders.
