# keep_calls

Keep Calls Going stops Discord leaving a DM or group DM call for you after you've been alone in it for 3 minutes, the "bandwidth patrol" message. The call stays until you leave it yourself.

Discord's own client does that leaving, not the server. Cinder hooks the check it makes (see [Calls in voice.md](../../docs/plugins/voice.md#calls)) and asks plugins on `calls.idle_disconnect`. This plugin drops every one, so Discord treats you as not alone. It has no settings. Turn it off to get Discord's rule back.

Server voice channels have no such rule. A server's AFK channel move is the server's setting and stays as it is.

Needs the `calls.stay` permission. Each call it keeps is logged once in its plugin log, `~/.cache/cinder/plugins/keep_calls.log`.

The plugin is the same file on every platform. It works where Cinder runs plugins, which is Linux x86-64 for now. Cinder already finds the function to hook in Discord's Windows and Intel Mac builds; it runs there once Cinder's hooks do ([Platforms in voice.md](../../docs/plugins/voice.md#platforms)).

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/keep_calls.wasm plugins/keep_calls/plugin.calx
cp plugins/keep_calls/plugin.toml ~/.config/cinder/plugins/keep_calls.toml
cp build/keep_calls.wasm ~/.config/cinder/plugins/keep_calls.wasm
cinder --enable keep_calls
```

`cinder --enable` lists the plugin's permissions and asks before turning it on. Or run it in dev mode: `cinder-dev plugins/keep_calls`. It needs a Cinder with the `calls.idle_disconnect` point (plan 29 or later).

In this repository, `make build/keep_calls.wasm` builds it and `make test-keep-calls` tests it with Cinder's hook.
