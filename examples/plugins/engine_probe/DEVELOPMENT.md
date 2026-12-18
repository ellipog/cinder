# Media Engine Probe

- Finds Phoenix's wrapper for nine engine methods by the text each one panics with, hooks them, and logs the first three calls' arguments and results.
- When `libdiscord_media_core.so` loads, hooks the functions whose panic locations name `video-encoders/src/probe.rs`, which test each video encoder, and logs their calls.

The log is in `~/.cache/cinder/native.log`.

## Build from source

```sh
make build/plugins/engine_probe.so
cp examples/plugins/engine_probe/plugin.toml ~/.config/cinder/plugins/engine_probe.toml
cp build/plugins/engine_probe.so ~/.config/cinder/plugins/engine_probe.so
cinder --enable engine_probe
```

Or run it in dev mode: `cinder-dev examples/plugins/engine_probe`.
