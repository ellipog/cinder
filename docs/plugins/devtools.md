# Devtools

Tools for writing plugins: a map of Phoenix's code, a dev mode that runs a plugin from its folder and reloads it as you edit, and an inspector that lists what's on screen.

## Atlas

`make atlas` writes a searchable map of your installed Phoenix build to `docs/plugins/atlas/`, made from the binary and the libraries next to it. It holds Discord's own strings, so it stays on your machine and isn't part of the repository.

| File | Has |
| --- | --- |
| [crates.md](atlas/crates.md) | Every crate the build's source paths name, with counts |
| [crates/](atlas/crates/) | One page per Discord crate: each source file, its functions, and the strings each function uses |
| [types/](atlas/types/README.md) | The Rust paths of Discord's types and methods, such as `discord_desktop_friends::nav::friends::FriendsPage` |
| [views.md](atlas/views.md) | GPUI views and models, and element ids with the file that sets each |
| [functions.md](atlas/functions.md) | What Cinder's plan finds in this build |
| `libs/` | The same crate pages for the media engine and the helpers |

Start from something you can see, such as a label or an element id, and search:

```sh
rg -n 'Send Friend Request' docs/plugins/atlas/crates
rg -n 'FriendsPage' docs/plugins/atlas/types
rg -n 'add-friend-send' docs/plugins/atlas/views.md
```

Each hit names the crate, the source file and the function, which is what a `view.<name>` or `element.<id>` point ([views.md](views.md)) or a native hook ([native.md](native.md)) needs.

Phoenix updates often. Make it, or remake it for a newer build, with:

```sh
make atlas                                   # the newest Phoenix in ~/.config/discord
make atlas PHOENIX=/path/to/bin/discord-phoenix
```

It takes about 5 seconds. Pages for crates the new build no longer has are removed.

### phx

`make build/phx` builds the tool the atlas comes from. It looks at one place in the binary at a time:

```sh
build/phx BINARY dis 0xc99d289           # disassembly, with strings and source locations named
build/phx BINARY at discord-desktop-friends/src/nav/friends.rs
build/phx BINARY str 'Send Friend Request'
build/phx BINARY callers 0x1515c0f0
```

Run `build/phx` for the full list of commands. Addresses are the build's own and change with every update, so a plugin finds code by strings and source paths, as Cinder's locators do, never by address.

## Dev mode

`cinder-dev` runs a plugin from its folder in the Discord that Cinder is running in, rebuilds and reloads it when a file changes, and shows its log and every bus message it gets.

```sh
make build/cinder-dev
build/cinder-dev path/to/my_plugin
```

The folder holds `plugin.toml` (or `manifest.toml`) and `plugin.calx`. A plugin with `trust = "native"` is built as a shared library, any other as WebAssembly.

| Option | Does |
| --- | --- |
| `--entry FILE` | Builds `FILE` instead of `plugin.calx` |
| `--root DIR` | Runs `calx build` in `DIR` |
| `--once` | Builds and stages once, then exits |
| `--stop NAME` | Stops the dev plugin `NAME` now |
| `--off` | Turns dev mode off |

Cinder runs dev builds only while dev mode is on: `enabled = true` under `[dev]` in `native.toml`. It's off until `cinder-dev` first runs, which turns it on and says so. Cinder reads it when Discord starts, so restart Discord after that first run. With it off, Cinder doesn't look in the dev folder at all.

What you see:

```
04:33:35.866  built my_plugin in 92 ms (generation 2); Cinder reloads it within a second
watching path/to/my_plugin; Ctrl-C stops the plugin

changed, rebuilding
04:33:38.021  built my_plugin in 88 ms (generation 3); Cinder reloads it within a second
  log  2026-12-17T03:33:38.4Z info started
04:33:40.123  filter     gateway.receive  replace in 3 ms
      in   {"t":"MESSAGE_CREATE","d":{"content":"hi"}}
      out  {"t":"MESSAGE_CREATE","d":{"content":"hei"}}
04:33:41.002  call       discord.request  done in 120 ms
      in   {"method":"GET","path":"/users/@me"}
```

- A build that fails prints calx's errors, and the last good build keeps running.
- Each bus message shows its kind, its point, handler or capability, what the plugin answered (`keep`, `replace`, `drop`, `failed`, `timeout`, or `sent` for events, which get no answer), how long it took, what went in and what came out.
- Ctrl-C stops `cinder-dev`, and Cinder stops the plugin within 5 seconds.
- A dev plugin gets the permissions its manifest lists without the install prompt, and a native one runs as Discord itself. Anything that can write to your cache folder can start one while dev mode is on, so turn it off with `cinder-dev --off` when you're done.
- If Discord goes down within 20 seconds of starting a build, the next Discord doesn't start that build, and its log says so. The next build starts as usual.

### Files

`cinder-dev` and Cinder talk through `<cache>/dev/<plugin>/`, where `<cache>` is `CINDER_CACHE`, else `~/.cache/cinder` on Linux, `~/Library/Caches/Cinder` on macOS and `%LOCALAPPDATA%\Cinder\cache` on Windows.

| File | Written by | Holds |
| --- | --- | --- |
| `manifest.toml` | cinder-dev | The plugin's manifest, copied at each build |
| `plugin.wasm` | cinder-dev | The build (`plugin.so`, `.dylib` or `.dll` when native) |
| `generation` | cinder-dev | Raised by each build; Cinder reloads the plugin when it changes, and stops it at `0` |
| `alive` | cinder-dev | Touched every second; Cinder stops the plugin when it's 5 seconds old |
| `log` | Cinder | The plugin's log lines |
| `trace` | Cinder | One JSON line per bus message and capability call |
| `starting` | Cinder | The build being started, until it has run 20 seconds |

A trace line:

```json
{"at":1765942420123,"kind":"filter","name":"gateway.receive","in":{"t":"MESSAGE_CREATE"},"status":"replace","out":{"t":"MESSAGE_CREATE"},"ms":3}
```

`kind` is `event`, `filter`, `render`, `ui`, `capability`, `timer`, `stop` or `call` (a capability the plugin called). A call started with `host.start` gets a second `call` line when it ends, with the `host.done` payload as `out` and `ms` counted from the start. Payloads over 4 KB are kept as a string, cut at 4 KB. `log` and `trace` start again past 8 MB, keeping the last as `log.old` and `trace.old`.

## Inspector

The inspector lists the views and elements on screen, with their names, ids and bounds, so you can find the view or element to hook.

A plugin that subscribes to `devtools.frame` gets the screen up to 4 times a second while something changes:

```json
{
  "views": [
    { "name": "FriendsPage", "type": "discord_desktop_friends::nav::friends::FriendsPage", "entity": "1284", "bounds": [312, 48, 1288, 952], "age_ms": 12 }
  ],
  "elements": [
    { "id": "add-friend-send", "view": "1284", "bounds": [1380, 120, 96, 32], "age_ms": 12 }
  ]
}
```

- `bounds` is `[x, y, width, height]` in the window, in logical pixels.
- `name` is the view's name for `view.<name>` points; `type` is its full Rust path, to search the atlas for.
- `view` is the entity of the view an element is in, or `"0"` when Cinder doesn't know it.
- GPUI keeps views that didn't change without drawing them again, so an entry stays listed for 3 seconds after it was last drawn. `age_ms` says how long ago that was.
- Both lists are sorted top to bottom, then left to right, and hold at most 4000 entries each.
- With no plugin subscribed, Cinder records nothing.
- If Discord goes down within 20 seconds of the inspector turning on, the inspector stays off from the next start on, until a different Cinder release is installed, and Cinder's log says so. Deleting `<cache>/plans/<build>.v<plan version>.inspect` lets it try again.

An inspector plugin's manifest:

```toml
name = "Inspector"
version = "1.0.0"
abi = 3
points = ["devtools.frame", "ui.channel_header"]
permissions = ["devtools.inspect", "ui.mount", "ui.modal"]
```

It keeps the latest `devtools.frame`, adds a button to the channel header, and on click opens a modal ([ui.md](ui.md#capabilities)) listing the frame it had:

```json
{
  "title": "On screen",
  "size": "large",
  "body": {
    "type": "column",
    "gap": 4,
    "children": [
      { "type": "text", "text": "view FriendsPage  312, 48  1288 x 952", "size": "sm" },
      { "type": "text", "text": "add-friend-send  1380, 120  96 x 32", "size": "sm" }
    ]
  },
  "actions": [{ "type": "button", "label": "Close", "on_click": "close" }]
}
```

## Points and permissions

| Point | Permission | Payload |
| --- | --- | --- |
| `devtools.frame` | `devtools.inspect` | The screen, as above |

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `devtools.inspect` | See the names, ids and places of what Discord shows on screen | Medium |

## In Cinder's code

- native/inspect.calx: `start_devtools()` offers `devtools.frame`. The views hooks call `inspect.recorder()` once, then `rec.view(type_name, entity, bounds)`, `rec.element(id, view, bounds)` and `rec.frame()` while `inspect.recording()` is true.
- native/inspect_dev.calx: the plugin host calls `watch(f)` at start and (re)starts or stops dev plugins when `f` is called, passes each plugin's job queue through `wrap(name, jobs)` before `bus.attach`, writes a dev plugin's log to `<dir>/log`, and reports its capability calls with `called(...)`.
- native/inspect_files.calx: the dev folder's layout, shared with tools/dev.calx.
- `make test-devtools` runs their tests.
