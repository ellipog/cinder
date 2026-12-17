# video_codec_fix

Stops Discord offering the video codecs you pick when it joins a call, so people streaming to you send one your computer decodes well. It's the fix for streams from a Mac that play badly on Linux (CIN-4).

| Setting | What it does |
| --- | --- |
| Don't use | Removes the codec from the list Discord sends the voice server. You can't send or receive it |
| Don't receive | Keeps the codec for sending, but tells the server you can't decode it |

Both are empty at first, and then the plugin does nothing: it only subscribes to `video.codecs` while a codec is picked, and Cinder only hooks Discord's voice gateway while a plugin is subscribed. A change takes effect the next time you join a call.

For a Mac's stream, start with **Don't receive: H.264**. If the stream still fails, add H.265. The steps to check it in a real call are in [docs/plugins/video-live-check.md](../../../docs/plugins/video-live-check.md).

Needs the `video.codecs` permission. The codec names are the ones Discord uses: `H265`, `H264`, `AV1`, `VP9`, `VP8`.

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/video_codec_fix.wasm examples/plugins/video_codec_fix/plugin.calx
cp examples/plugins/video_codec_fix/plugin.toml ~/.config/cinder/plugins/video_codec_fix.toml
cp build/video_codec_fix.wasm ~/.config/cinder/plugins/video_codec_fix.wasm
cinder --enable video_codec_fix
```

`cinder --enable` lists the plugin's permissions and asks before turning it on. Or run it in dev mode: `cinder-dev examples/plugins/video_codec_fix`.

In this repository, `make build/video_codec_fix.wasm` builds it and `make test-video` tests it with the rest of video.
