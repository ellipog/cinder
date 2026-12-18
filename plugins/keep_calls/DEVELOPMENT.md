# Keep Calls Going

Each call it keeps is written once to its log, `~/.cache/cinder/plugins/keep_calls.log`.

## How it works

Discord's own client does the leaving, not the server. Its idle-call manager asks one function which call you're alone in, starts a 3 minute timer, and leaves when the timer runs out if you're still alone. Cinder hooks that function and, when it finds you alone, asks plugins on `calls.idle_disconnect`. This plugin drops every one, so Discord treats you as not alone: it doesn't start the timer, stops one it started, and doesn't leave. More in [Calls in voice.md](https://github.com/ellipog/cinder/blob/main/docs/plugins/voice.md#calls).

## Permissions

| Permission | Why |
| --- | --- |
| `calls.stay` | Keeps you in a call Discord would leave because you're alone in it |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/keep_calls.wasm plugins/keep_calls/plugin.calx
cp plugins/keep_calls/plugin.toml ~/.config/cinder/plugins/keep_calls.toml
cp build/keep_calls.wasm ~/.config/cinder/plugins/keep_calls.wasm
cinder --enable keep_calls
```

`cinder --enable` lists the plugin's permissions and asks before turning it on. Or run it in dev mode: `cinder-dev plugins/keep_calls`. It needs a Cinder with the `calls.idle_disconnect` point (plan 29 or later).

In this repository, `make build/keep_calls.wasm` builds it and `make test-keep-calls` tests it with Cinder's hook.
