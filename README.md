<picture>
  <source media="(prefers-color-scheme: dark)" srcset="brand/cinder-white.svg">
  <img src="brand/cinder.svg" width="320" alt="Cinder">
</picture>

Cinder is a client mod framework for Discord Phoenix, Discord's native desktop client, on Linux (x86_64 and arm64), Windows (x64 and arm64) and macOS (Apple silicon). It's written in Calx and runs inside Phoenix, where it builds its settings pages and its plugins' UI from Discord's own components. Plugins can also change what Discord sends and receives, and hook its internal functions. Discord's files are never changed.

## Install

Linux and macOS:

```sh
curl -fsSL https://cinder.moe/install.sh | sh
```

Windows (PowerShell):

```powershell
irm https://cinder.moe/install.ps1 | iex
```

The script downloads the release for your system from [GitHub Releases](https://github.com/ellipog/cinder/releases), checks it against the release's `SHA256SUMS` and runs `cinder install`. `cinder update` installs only releases signed by Cinder's release key ([docs/security.md](docs/security.md#cinders-own-releases)). Releases are built for Linux (`x86_64`, `arm64`), Windows (`x86_64`, `arm64`) and macOS (`arm64`).

You can also download the binary for your system from the latest release and run it. In a terminal it installs. Started without a terminal on Linux, for example by double-clicking it, it opens its installer window.

`cinder install` puts the release in `~/.local/share/cinder/releases/` (or `$XDG_DATA_HOME/cinder/releases/`), links `~/.local/bin/cinder` to it and adds two entries to the app launcher:

- **Discord** takes the place of Discord's own entry and starts Discord with Cinder in it. It also opens `discord://` links. If you had your own `discord.desktop` in `~/.local/share/applications`, it's kept in `~/.local/share/cinder/discord.desktop.yours`, and `cinder uninstall` puts it back.
- **Cinder** opens Cinder's window, to update, repair or remove it.

If Phoenix is open, the install asks before closing it. Phoenix is asked to quit normally and is never force-quit.

On macOS, run `cinder launch` to start Discord with Cinder. If Discord is open without Cinder, that closes it first. Discord's own icon starts it without Cinder. Cinder loads into its own copy of Discord, so it has to read Discord's folder, `~/Library/Application Support/discord`. macOS 27 blocks other apps from that folder without asking. The installer then opens **System Settings > Privacy & Security > Full Disk Access**, where you turn on your terminal app, and tries again when you press Enter. Full Disk Access lets everything you run in that terminal read all your files. Krisp noise suppression is off in Cinder's copy, since it only runs in an app Discord signed; Discord offers Standard noise suppression instead.

Cinder doesn't change Discord's files, so Discord keeps updating itself. When it restarts after an update, Cinder loads again.

Installing removes an earlier Cinder that was set up with Sunbird or the old Cinder installer.

## Commands

```sh
cinder                       # install, or open Cinder's window when started without a terminal
cinder install [--yes]       # install, repair or update in place; --yes closes Phoenix without asking
cinder update [--yes]        # download and install the latest release
cinder update --check        # print whether there's a newer release, as TOML
cinder uninstall [--purge]   # remove Cinder; --purge also removes your config, plugins and cache
cinder status                # what's installed and whether Phoenix was found
cinder launch [--after PID]  # start Discord with Cinder; --after waits up to 30 s for process PID to end first
cinder version               # print the version
cinder locate EXE OUT        # write the plan for a Phoenix executable
```

The plugin and store commands are under [Plugins](#plugins).

## How it works

`cinder launch` starts the selected Phoenix (`~/.config/discord/install-state/phoenix.toml`) with `libcinder.so` in `LD_PRELOAD`. Inside Phoenix:

1. Cinder reads the running build ID and looks for a plan in `~/.cache/cinder/plans/`. The first start of a new build runs `cinder locate`, which finds the functions Cinder needs in the stripped executable from strings, source locations and call patterns. This takes about a second.
2. It installs inline hooks before Phoenix's `main` runs, and builds its controls by calling Phoenix's own GPUI and Mana component functions.
3. Each part of the plugin API registers its points and capabilities. Then the native plugins that are on are loaded, and the plugin host starts the WebAssembly plugins that are on.
4. A part whose locator fails is left out. The rest of Cinder still loads.
5. If two starts in a row don't stay up for 20 seconds, or Cinder stops on an error in its own code, Cinder stays out of that build until a different Cinder release is installed.
6. When Phoenix restarts itself, for example after an update, the new process gets Cinder again. Other programs Phoenix starts don't.

Cinder writes its log to `~/.cache/cinder/native.log`. If Cinder stops on an error, the log says where. A WebAssembly plugin's log is `~/.cache/cinder/plugins/<Name>.log`.

## In Discord

Cinder adds its own section to Discord's settings, with three pages:

- **Cinder**: the version and updates, a switch to check for updates when Discord starts, the plugins folder, and links to the website, GitHub and issue reports.
- **Plugins**: a card for each installed plugin with its switch, permissions and settings page, the store's plugins (Discover), and the store's review queue (Review) when the store's admin key is on this computer.
- **Experiments**: Discord's experiments, what Discord assigned, and overrides that stay on this computer. Not yet checked in Discord.

Everything else Cinder adds to Discord comes from plugins.

## Requirements

- Running: Linux (`x86_64` or `arm64`, glibc 2.34+, `pgrep` and `prlimit`), Windows (`x64` or `arm64`), or macOS (`arm64`).
- Building: [Calx](https://calxlang.com), a C compiler, and `wasm-ld` (from LLD). `calx run tools/build_dist.calx` (or `make dist`) downloads Wasmtime 48.0.11 into `build/` and checks its SHA-256 before extracting the C API. `make test` also needs Make, `ffmpeg` and `ffprobe`.

## Plugins

There are two kinds of plugin:

- **WebAssembly plugins** (ABI 3) are sandboxed. Each one is a Wasmtime instance on its own thread inside Discord. It reaches Discord through Cinder's bus: it subscribes to points to get events, change or drop payloads, or add UI, and calls capabilities by name with JSON. Points and capabilities sit behind permissions, and a plugin gets only the permissions its manifest lists.
- **Native plugins** (`trust = "native"` in the manifest) are shared libraries loaded into Discord with full access. They can find, hook and call any function in Phoenix and the libraries it loads, and read and write its memory. Turning one on asks first. Only install native plugins from authors you trust.

A theme plugin has no code: it's a manifest and a folder of colors and fonts.

| Area | Covers |
| --- | --- |
| [host](docs/plugins/host.md) | The WebAssembly host, ABI 3, the manifest, permissions, storage, files, timers, settings pages, `network.fetch` |
| [native](docs/plugins/native.md) | Native plugins: hooks into Phoenix's internals |
| [network](docs/plugins/network.md) | Gateway and REST filters, requests as the signed-in user, a cache of servers, channels and messages |
| [views](docs/plugins/views.md) | Wrapping, replacing, adding to or hiding any view or element |
| [ui](docs/plugins/ui.md) | UI trees of Discord's components at mount points: menus, the message box, profiles, settings pages, toasts |
| [media](docs/plugins/media.md) | Images, attachments, links, saving, uploads, the clipboard |
| [voice](docs/plugins/voice.md) | Voice messages, the audio engine's devices, volumes and levels |
| [video](docs/plugins/video.md) | Screen share and camera streams and their stats, the encoders and decoders Discord picks, decode errors, the codecs it offers in calls |
| [theme](docs/plugins/theme.md) | Theme tokens, fonts, custom themes |
| [app](docs/plugins/app.md) | Navigation, keyboard shortcuts, the window and its title, links, desktop notifications |
| [experiments](docs/plugins/experiments.md) | Listing Discord's experiments and overriding them on this computer |
| [devtools](docs/plugins/devtools.md) | Dev mode, the inspector, a map of Phoenix's code |

Most of the plugin API is unit-tested and run in the plugin host outside Discord, but not yet checked inside Discord. [docs/plugins/README.md](docs/plugins/README.md) is the full reference.

### Installing a plugin

A plugin's files go in the `plugins` folder of Cinder's config directory: `~/.config/cinder/`, `$XDG_CONFIG_HOME/cinder/`, or `$CINDER_CONFIG` when it's an absolute path.

| Kind | Files |
| --- | --- |
| WebAssembly | `<Name>.toml` and `<Name>.wasm` |
| Native | `<Name>.toml` and `<Name>.so` |
| Theme | `<Name>.toml` and `<Name>/theme.toml` |

Turn it on in the Plugins page, or in a terminal:

```sh
cinder --list                             # JSON: each plugin's ABI, whether it's on, any problem with its files, and an ABI 3 plugin's permissions
cinder --enable NAME                      # turn a plugin on; a native plugin or one with permissions asks first
cinder --enable NAME --trust-native       # turn a native plugin on without being asked
cinder --enable NAME --grant-permissions  # turn a WebAssembly plugin on with its permissions without being asked
cinder --disable NAME                     # turn a plugin off
```

Before turning on an ABI 3 plugin, `cinder --enable` lists each permission it asks for with its risk, and the hosts it may fetch from, then asks. Without a terminal it needs the flag instead. The plugin's card on the Plugins page lists the same permissions, and turning on a native plugin or one with a high-risk permission asks there first. A plugin with no permissions goes on without a question. [docs/plugins/README.md](docs/plugins/README.md#permissions) has the details.

From a checkout, `./cinder` takes the same commands. Switches are saved under `[plugins]` in `native.toml` in the config directory. WebAssembly plugins start with Discord, so turning one on or off takes effect when Discord restarts.

### Official plugins

Each plugin's README appears in its About tab. Build instructions and implementation notes are in `DEVELOPMENT.md` beside it.

| Plugin | Kind | Does |
| --- | --- | --- |
| [Message Logger](plugins/message_logger) | WebAssembly | Search deleted messages, earlier edits and ghost pings on this device |
| [Keep Calls Going](plugins/keep_calls) | WebAssembly | Stay in a DM call when everyone else leaves |
| [Media Codecs](plugins/media_codecs) | Native | Play AAC audio and H.265 video when Discord can't decode them |
| [Hide Blocked Users](plugins/hide_blocked) | WebAssembly | Hide blocked users' messages without leaving a placeholder |
| [DM Wallpapers](plugins/dm_wallpaper) | WebAssembly | Share a photo or GIF as the background of a DM or group chat |
| [Translator](plugins/translator) | WebAssembly | Translate messages in place or translate your replies before sending |
| [Screen Share Picker](plugins/screen_share) | Native | Share windows and screens from Discord's own picker on Hyprland |

`make build/message_logger.wasm`, `build/keep_calls.wasm`, `build/plugins/media_codecs.so`, `build/hide_blocked.wasm`, `build/dm_wallpaper.wasm`, `build/translator.wasm` and `build/plugins/screen_share.so` build them. `make test-message-logger`, `test-keep-calls`, `test-media-codecs`, `test-hide-blocked`, `test-dm_wallpaper`, `test-translator` and `test-screen-share` test them outside Discord.

### Examples

The [example plugins](examples/plugins/) show how to use the SDK. See each example's `DEVELOPMENT.md` for plugin-specific build notes where needed.

| Plugin | Kind | Does |
| --- | --- | --- |
| [LibreTranslate](examples/plugins/translate) | WebAssembly | Automatically translate conversations using your own server |
| [Save Image](examples/plugins/save_image) | WebAssembly | Right-click an image in chat to save it to Downloads |
| [Voice Messages](examples/plugins/voice_messages) | WebAssembly | Record a voice message and listen back before sending it |
| [Call Video Codecs](examples/plugins/video_codec_fix) | WebAssembly | Choose which video codecs Discord can send or receive in calls |
| [Tide](examples/plugins/theme) | Theme | Give Discord teal accents, softer backgrounds and Roboto type |
| [Plugin UI Demo](examples/plugins/ui_mounts) | WebAssembly | Try sample controls in Discord's menus, chat and settings |
| [Plugin Host Demo](examples/plugins/host_demo) | WebAssembly | Test how Cinder handles events, timers, storage and requests |
| [Media Engine Probe](examples/plugins/engine_probe) | Native | Log media engine calls and disable camera background effects |
| [Relative Time](examples/plugins/relative_time) | ABI 2 menu | Copy a timestamp that updates as time passes, like "5 minutes ago" |
| [Cinder Accent](examples/cinder_accent.calx) | ABI 1 accent | Choose black on light backgrounds and white on dark backgrounds |

`make build/<name>.wasm` builds a WebAssembly example, and `make build/plugins/engine_probe.so` the native one. `make test-translate`, `test-media` (save_image), `test-voice`, `test-video`, `test-theme`, `test-ui`, `test-host` and `test-plugins` (relative_time) test them outside Discord.

### Writing a plugin

Write it in Calx with [sdk.calx](sdk.calx), or in any language that builds to WebAssembly, against the ABI in [host.md](docs/plugins/host.md#abi-3). A native plugin uses [sdk_native.calx](sdk_native.calx) ([native.md](docs/plugins/native.md)).

```sh
make build/cinder-dev
build/cinder-dev FOLDER
```

`cinder-dev` runs the plugin in `FOLDER` (`plugin.toml` and `plugin.calx`) in the Discord Cinder is running in, without installing it. It rebuilds and reloads the plugin when a file changes, and prints its log and every call it makes ([devtools.md](docs/plugins/devtools.md)).

`make atlas` writes a map of your Phoenix build to `docs/plugins/atlas/`, to search for the views, element ids and functions a plugin needs. It holds Discord's own strings, so it stays on your machine.

### Store

The store builds each plugin from its source and reviews it before anyone can install it. It takes menu plugins (ABI 2) and ABI 3 plugins. A native plugin is taken only from the store's admin and built for Linux x86_64 ([native.md](docs/plugins/native.md#the-store)).

```sh
cinder store refresh       # fetch the store's index
cinder store list
cinder store install NAME  # installs it turned off; cinder --enable NAME turns it on
cinder publish [DIR]       # send the plugin's source in DIR, or the current folder, for review
```

The Plugins page's Discover tab installs from the store too.

### ABI 1 and 2

Cinder's first two plugin kinds still work. Accent plugins (ABI 1) pick a color for light and dark backgrounds. Menu plugins (ABI 2) add items to Discord's message, user, channel and server menus, and clicking one copies the text the plugin returns. Each call runs in a worker process, and a menu plugin gets only the IDs of what was clicked. `cinder --plugins` runs the accent plugins and prints their colors as JSON. [docs/plugins/abi-1-2.md](docs/plugins/abi-1-2.md) has their manifests, exports and limits.

## Development

```sh
make app                        # the debug cinder, the plugin worker and the ABI 1 and 2 examples, for ./cinder
make build/native/libcinder.so  # the library Cinder loads into Phoenix
make dist                       # one-file release at build/dist/cinder-linux-x86_64, with SHA256SUMS
make test                       # unit tests, the example plugins in the plugin host, and install tests in temporary homes
make test-<area>                # one area's tests, such as make test-host or make test-voice
make build/phx                  # the reverse engineering tool used to write the locators
```

`./cinder launch` loads the installed release's `libcinder.so`, not one built in the checkout.

`test-media` (needs the internet), `test-devtools` and `test-registry` (needs `bwrap`) aren't part of `make test`.

`build/phx BINARY COMMAND` looks at one place in a Phoenix binary at a time: `str TEXT`, `xref ADDR`, `callers ADDR`, `dis ADDR`, `plan` and more. Run `build/phx` for the full list.

`make dist CINDER_VERSION=1.2.3` sets the version the release reports. Pushing a `v*` tag builds the release files with [the release workflow](.github/workflows/release.yml) and publishes them on GitHub Releases as a pre-release. `cinder admin sign-release VERSION` signs it, and prints the commands that upload the signature and make it the latest release.

The Cinder code is MIT licensed.

[Brand assets](brand/) · [MIT license](LICENSE)

<!-- Acta board: aaen-studios/cinder -->
