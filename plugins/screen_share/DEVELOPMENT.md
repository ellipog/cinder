# Screen Share Picker

## Dependencies

- Linux with Hyprland, which has to offer `ext-image-copy-capture-v1`, `ext-image-capture-source-v1`, `ext-foreign-toplevel-list-v1` and `hyprland-toplevel-mapping-v1`. Tested with 0.57.2.
- PipeWire, libwayland-client and a running xdg-desktop-portal: the engine takes its answers only from the portal's name on the bus. libgbm for frames that stay on the GPU; without it they go through shared memory.
- librsvg and Cairo for icons that are SVG files. Without them those windows show without an icon.

The plugin opens the libraries with `dlopen`. When a protocol or a library it can't do without is missing, it logs why to `~/.cache/cinder/native.log` and changes nothing.

## How it works

Discord has its own source picker on Linux, but on Wayland its media engine (`libdiscord_media_core.so`) says that only the system's picker works, and opens every capture through the desktop portal.

1. **The picker** (`plugin.calx`). Hooks on four of Phoenix's calls to the engine answer them from Hyprland: `capture_picker_only` (no), `capture_source_list` (windows and screens, from `j/clients` and `j/monitors`), and `capture_previews` and `capture_preview` (still pictures, `shots.c`). `answers.calx` builds the answers with Phoenix's allocator, since Phoenix frees them. `apps.calx` finds each window's app name and icon from its desktop entry.
2. **The pick.** A window's id is `window:` and its Hyprland address, a screen's is `screen:` and its number. The engine reads those as a window and a screen, and its opener refuses both on Linux. A hook on the opener keeps the pick and has the opener ask the portal instead.
3. **The portal's answer** (`portal.calx`). The engine reads the session bus's address from `DBUS_SESSION_BUS_ADDRESS`. The plugin changes that name inside the engine's memory to `CINDER_SHARE_BUS_ADDRESS`, which points at a socket of its own in `$XDG_RUNTIME_DIR/cinder-share`. It passes every message on to the real bus, except the screen cast calls that follow a pick. Those it answers itself.
4. **The capture** (`capture.c`). Each share captures its window or screen with `ext-image-copy-capture` into a PipeWire stream of its own, on its own thread. When the window's size changes, the share waits until the size holds still for 80 ms (300 ms at most), then offers the stream's new format. When the window closes, the portal session closes, which ends the share in Discord.

The sound is Discord's. The engine's Linux sound share records the audio streams of one process and its children, and takes the process from the source list, where the plugin puts each window's process.

## Limits

- The engine has to run inside Discord's own process.
- A share sends at most 60 frames a second.
- Turning the plugin off takes effect at once for new shares. A share that is running goes on until it ends.
- The opener is found by its error text, and the answer is kept in `~/.cache/cinder/native/screen_share`. If a Discord update changes it, the plugin logs `Discord's picker stays off` and Discord uses the portal's picker.

## Hooks and threads

Every hook goes in on the main thread at start, or inside the `on_module` callback for the engine. Cinder opens libc while it holds the lock that `on_module` waits for, so a hook from another thread can stop Discord while it loads a library ([CIN-103](https://acta.aaenz.no/aaen-studios/cinder#CIN-103)).

## Protocols

The files in `protocol/` are `wayland-scanner`'s output for the protocols above, `linux-dmabuf-v1` and the core protocol's interfaces. To make them again, for each protocol's XML file:

```sh
wayland-scanner client-header PROTOCOL.xml protocol/PROTOCOL.h
wayland-scanner private-code PROTOCOL.xml protocol/PROTOCOL.c
```

## Installing

Building it needs the headers of wayland-client and libpipewire-0.3. From the repository's root:

```sh
make build/plugins/screen_share.so
cp plugins/screen_share/plugin.toml ~/.config/cinder/plugins/screen_share.toml
cp build/plugins/screen_share.so ~/.config/cinder/plugins/screen_share.so
cinder --enable screen_share
```

`cinder-dev` can't build it yet, since it links the C part as an archive. The `[build]` table in `plugin.toml` says how the store builds it.

## Testing

`make test-screen-share` runs the unit tests and builds the plugin as the store does. It needs no desktop.

`make build/screen_share_live` builds a program that asks for a share as the engine does, on the Hyprland it runs in, and prints the PipeWire node to view:

```sh
build/screen_share_live window ADDRESS SECONDS
build/screen_share_live screen NUMBER SECONDS
build/screen_share_live portal 0 SECONDS
```

The address is the window's from `hyprctl clients`, in decimal. `portal` picks nothing, so the real portal answers. `CINDER_SHARE_DEBUG=1` logs what each share does.
