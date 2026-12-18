# Voice Messages

Adds a microphone button to the message box. It records a voice message, lets you play it back, and sends it as a Discord voice message, with the waveform and length Discord shows.

| Step | Buttons |
| --- | --- |
| Idle | Record |
| Recording | Cancel, Stop (the tooltip shows the time so far) |
| Recorded | Delete, Play it back, Send |
| Sending | Sending |

One recording at a time: starting one in another channel is refused until the first is sent or deleted. A recording stops by itself at 20 minutes.

Cinder does the recording, encoding and upload ([docs/plugins/voice.md](../../../docs/plugins/voice.md)). This plugin is the buttons.

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/voice_messages.wasm examples/plugins/voice_messages/plugin.calx
cp examples/plugins/voice_messages/plugin.toml ~/.config/cinder/plugins/voice_messages.toml
cp build/voice_messages.wasm ~/.config/cinder/plugins/voice_messages.wasm
cinder --enable voice_messages
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

Or run it in dev mode: `cinder-dev examples/plugins/voice_messages`.

`make test-voice` builds it and runs it in the plugin host against a fake Discord (tests/voice_e2e.calx).
