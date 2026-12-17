# Cinder plugin API

Cinder plugins change Discord's desktop app (Phoenix) from inside it. They filter what Discord receives and sends, add Discord's own components to its views, and use capabilities such as saving files or making requests to Discord. Each capability sits behind a permission, and people see a plugin's permissions before they turn it on.

## Two tiers

| | WebAssembly plugins | Native plugins |
| --- | --- | --- |
| Manifest | `trust = "wasm"` (default) | `trust = "native"` |
| Runs as | A sandboxed Wasmtime instance in Discord, on its own thread | A shared library loaded into Discord |
| Reaches Discord through | The bus: points and capabilities, JSON in and out | The bus, plus locators, inline hooks, Phoenix's functions and memory |
| Limits | Permissions, deadlines, memory, the manifest's hosts | None. Turning one on needs the user's explicit confirmation, and the store takes them only from its admin |
| Docs | [host.md](host.md) | [native.md](native.md) |

A native plugin can add points and capabilities for WebAssembly plugins, so what the areas below don't cover yet can still be built.

## The bus

Everything a WebAssembly plugin does goes through the bus (native/bus.calx):

| | |
| --- | --- |
| Points | Named `<area>.<name>`, such as `menu.message` or `gateway.receive`. A plugin subscribes to one and then gets its events (`emit`), filters its payloads (`filter`: change or drop them), or adds UI at it (`contributions`). A hook checks `wants(point)` first, so a point nobody subscribes to costs one atomic load |
| Capabilities | Named `<area>.<verb>`, such as `files.save`. Called by name with JSON, answered with JSON |
| Permissions | Named `<area>.<verb>`, each with one plain line and a risk. Every subscription and capability call is checked. An area that gates part of an answer on another permission checks it with `holds(plugin, permission)` |

Payloads are JSON. Ids are strings.

## ABI 3

A WebAssembly plugin exports handlers (`cinder_init`, `cinder_event`, `cinder_filter`, `cinder_ui`, `cinder_capability`) and imports 19 functions from module `cinder`:
- subscribe and emit;
- call a capability by name;
- reply;
- log;
- storage;
- timers;
- time;
- random bytes;
- state slots;
- provide.

[host.md](host.md#abi-3) has the full ABI for any language. In Calx, [sdk.calx](../../sdk.calx) wraps it and builds UI trees.

ABI 1 (accent colors) and ABI 2 (menu items) plugins keep working as before ([abi-1-2.md](abi-1-2.md)).

## Manifest

`<Name>.toml` beside `<Name>.wasm`:

```toml
name = "Translate"
version = "1.2.0"
authors = ["Ada"]
description = "Translates messages"
abi = 3
permissions = ["network.fetch", "ui.mount"]
points = ["menu.message", "ui.message_accessory"]
hosts = ["api.example.com"]
```

It also takes `title` (the name people see, when it differs from `name`), `trust`, `provides`, `memory`, `after` and typed `[[settings]]` (switch, text, number, select, color, keybind, list), which Cinder draws as a settings page. Each key and rule: [host.md](host.md#manifest).

## Permissions

The catalog is native/host_perms.calx: each permission's name, the one line people see, and its risk (low, medium or high). Each area lists its permissions in its doc, and the capability `host.permissions` gives the catalog as JSON.

A native plugin's permissions start with `native.code`, which it has for being native. A permission the catalog doesn't know shows as "Unknown permission", high risk.

| Where | Shows | Asks |
| --- | --- | --- |
| `cinder --enable NAME` | Each permission's line, name and risk, and the manifest's `hosts` after `network.fetch` | Before turning on a native plugin or one with any permission. Without a terminal, a native plugin needs `--trust-native` and a WebAssembly one `--grant-permissions` |
| `cinder --list` | `permissions` (name, description, risk) and `hosts` for each ABI 3 plugin with a valid manifest | No |
| The Plugins page | A Permissions list on each card, high-risk ones marked, with the hosts after `network.fetch` | Before turning on a native plugin or one with a high-risk permission: the card lists the high-risk ones, with Turn on and Cancel |
| The store's Review tab | Each submission's permissions, with name and risk | No |

A plugin with no permissions goes on without a question. `cinder-dev` runs a plugin without asking.

## Areas

| Area | Doc | Covers |
| --- | --- | --- |
| Host | [host.md](host.md) | The WebAssembly host, ABI 3, the manifest, permissions, storage, files, timers, settings, `network.fetch`, calls that don't wait |
| Native | [native.md](native.md) | Native plugins: hooks into Phoenix's internals |
| Network | [network.md](network.md) | Gateway and REST filters, requests as the user, the state cache |
| Views | [views.md](views.md) | Wrapping, replacing, adding to or hiding any view or element |
| UI | [ui.md](ui.md) | UI trees of Discord's components, mount points, modals, toasts |
| Media | [media.md](media.md) | Images, attachments, links, saving, uploads, the clipboard |
| Voice | [voice.md](voice.md) | Voice messages, the audio engine |
| Video | [video.md](video.md) | Screen share and camera streams and their stats, the encoders and decoders Discord picks, decode errors, the codecs it offers in calls |
| Theme | [theme.md](theme.md) | Theme tokens, fonts, custom themes |
| App | [app.md](app.md) | Navigation, keyboard shortcuts, the window and its title, links, desktop notifications |
| Experiments | [experiments.md](experiments.md) | Listing Discord's experiments, overriding them on this computer |
| Devtools | [devtools.md](devtools.md) | Dev mode, the inspector, the map of Phoenix |

## Build, test, publish

Build a Calx plugin to WebAssembly:

```sh
calx build --target wasm32 -o build/translate.wasm translate.calx
```

To try it in Discord, run `cinder-dev FOLDER` on a folder with `plugin.toml` and `plugin.calx` ([devtools.md](devtools.md)). It rebuilds and restarts the plugin when a file changes, and shows its log and every call it makes.

To install it by hand, copy `<Name>.toml` and `<Name>.wasm` to `~/.config/cinder/plugins/` and run `cinder --enable <Name>`. It lists the plugin's permissions and asks ([Permissions](#permissions)), then adds `<Name> = true` under `[plugins]` in `~/.config/cinder/native.toml`. The plugin starts with Discord.

`make test-host` runs the host's tests, with [examples/plugins/host_demo](../../examples/plugins/host_demo) loaded in the host outside Discord. Copy [tests/host_e2e.calx](../../tests/host_e2e.calx) to test your own plugin the same way.

`cinder publish [DIR]` sends a plugin's source to the store, which builds and reviews it. A native plugin is taken only from the store's admin ([native.md](native.md#the-store)).
