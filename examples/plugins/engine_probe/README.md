# engine_probe

A native plugin that logs Discord's calls into its media engine.

- Finds Phoenix's wrapper for nine engine methods by the text each one panics with, hooks them, and logs the first three calls' arguments and results.
- Answers `supports_video_background_filter` with false, so Settings > Voice & Video shows no Video Background choices under the camera preview.
- When `libdiscord_media_core.so` loads, hooks the functions whose panic locations name `video-encoders/src/probe.rs`, which test each video encoder, and logs their calls.

Everything it logs goes to `~/.cache/cinder/native.log`. [docs/plugins/native.md](../../../docs/plugins/native.md#worked-example-engine_probe) walks through the code.

```sh
make build/plugins/engine_probe.so
cp examples/plugins/engine_probe/plugin.toml ~/.config/cinder/plugins/engine_probe.toml
cp build/plugins/engine_probe.so ~/.config/cinder/plugins/engine_probe.so
cinder --enable engine_probe
```

Or run it in dev mode: `cinder-dev examples/plugins/engine_probe`.
