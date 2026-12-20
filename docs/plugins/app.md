# App

App covers where Discord is and taking it somewhere else, keyboard shortcuts, the window and its title, the links Discord opens, and desktop notifications.

| Name | Kind | Status |
| --- | --- | --- |
| `nav.changed` | point | Comes in Discord when the title changes. Not yet checked when a channel opens |
| `nav.location` | capability | Answers in Discord with the title. Not yet checked with a channel open |
| `nav.open` | capability | Link building unit-tested. Not yet run in Discord |
| `keys.bind`, `keys.unbind`, `keys.pressed` | capabilities, point | Binding answers in Discord. Key presses unit-tested on fake key events only |
| `keys.down` | point | Unit-tested on fake key events. Not yet checked in Discord |
| `keys.run` | capability | Not yet run in Discord. Part of the key event it builds is guessed |
| `search.open`, `search.switcher` | capabilities | Press Mod+F and Mod+K through `keys.run`. Not yet run in Discord |
| `window.title` | point | Runs in Discord on its real title. Not yet checked that the window shows the new title |
| `window.get`, `window.set` | capabilities | `window.get` answers in Discord. Only the title's method is confirmed; the focus and full-screen ones are inferred. `window.set` not yet run in Discord |
| `links.open` | point | Unit-tested. Not yet checked in Discord |
| `notify.show` | capability | The command for each system is unit-tested. Not yet shown on any system |

Mod is Ctrl, or Command on macOS. "Not yet checked in Discord" means the hooks are located in Phoenix 2.0.101652 and the code runs in unit tests, but it hasn't run inside Discord yet.

Not done yet:

- Global shortcuts that work outside Discord. Phoenix registers its own through the desktop's GlobalShortcuts portal, and Cinder doesn't add to that session yet.
- Intercepting, changing or hiding Discord's own notifications.
- The badge, the unread count, the tray menu and minimise to tray.
- Reading or changing Discord's user settings. This waits on the network area's requests as the user.
- Presence and activities.
- Typing indicators, read states and unread markers.
- Opening a user profile or a settings page. Phoenix's link router has no route for either.

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `nav.open` | Open channels, messages, servers and pages in Discord | Low |
| `nav.read` | See which channel or page you have open | Medium |
| `keys.app` | Add keyboard shortcuts inside Discord | Low |
| `keys.read` | See every key you press in Discord, and block keys | High |
| `keys.run` | Press keys in Discord for you | High |
| `search.open` | Open Discord's search and quick switcher | Low |
| `window.manage` | Change Discord's window title, focus it, minimize, maximize or make it full screen | Low |
| `links.handle` | See, change and block the links Discord opens | Medium |
| `notify.show` | Show desktop notifications | Low |

| Point | Permission to subscribe |
| --- | --- |
| `nav.changed` | `nav.read` |
| `window.title` | `window.manage` |
| `keys.down` | `keys.read` |
| `keys.pressed` | `keys.app` |
| `links.open` | `links.handle` |

| Capability | Permission |
| --- | --- |
| `nav.open` | `nav.open` |
| `nav.location`, `window.get` | `nav.read` |
| `keys.bind`, `keys.unbind` | `keys.app` |
| `keys.run` | `keys.run` |
| `search.open`, `search.switcher` | `search.open` |
| `window.set` | `window.manage` |
| `notify.show` | `notify.show` |

## Where Discord is

`nav.changed` is an event. It comes when Discord opens a channel and when the window's title changes, which happens on every page:

```json
{ "channel": "1100000000000000001", "title": "#general | My Server" }
```

- `channel` is the channel Discord opened last, or `null` before it has opened one. Pages that aren't channels (Friends, a server's settings) don't change it, so read `title` for those.
- `title` is the window's title as Discord sets it, before any `window.title` filter.

`nav.location` gives the same object at any time. It takes `{}`.

## Taking Discord somewhere

`nav.open` opens a channel, a message, a server or a page, the same way a link from the browser does.

```json
{ "channel": "1100000000000000001" }
{ "channel": "1100000000000000001", "guild": "1100000000000000002" }
{ "channel": "1100000000000000001", "guild": "1100000000000000002", "message": "1100000000000000003" }
{ "guild": "1100000000000000002" }
{ "page": "friends" }
{ "page": "message-requests" }
{ "url": "https://discord.com/channels/1100000000000000002/1100000000000000001" }
```

- A `channel` without `guild` opens as a DM or group DM.
- `url` takes a `discord://` link, or a link on `discord.com`, `ptb.discord.com`, `canary.discord.com` or `discordapp.com`, at most 2000 bytes. Other sites are refused.
- Ids may be strings or numbers.
- It answers `{}` once Discord has taken the link, which can be up to 3 seconds. Before Discord has finished starting, it fails with "Discord hasn't started yet".

## Keyboard shortcuts

`keys.bind` adds a shortcut inside Discord. When it's pressed in Discord's window, the plugin that bound it gets the event `keys.pressed`, and Discord doesn't see the key.

```json
{ "id": "toggle", "keys": "Ctrl+Shift+K" }
{ "id": "toggle", "setting": "toggle_key" }
```

- `id` is the plugin's own name for the shortcut, at most 64 bytes. Binding an id again replaces it. A plugin keeps at most 64 shortcuts.
- The shortcut holds Ctrl, Alt or Super, or is a function key. A key that types (`A`, `Shift+A`, `Enter`) can be bound only by a plugin that also holds `keys.read`.
- `setting` names one of the plugin's `keybind` settings ([host.md](host.md#manifest)). Cinder reads its value when `keys.bind` is called. When someone changes the setting, the plugin gets `settings.changed` and calls `keys.bind` again with the same id.
- It answers with the shortcut as Cinder reads it: `{ "keys": "ctrl+shift+k", "key": "k", "ctrl": true, "alt": false, "shift": true, "meta": false }`.

`keys.pressed` goes only to the plugin that bound the shortcut, whether or not it subscribed:

```json
{ "id": "toggle", "keys": "ctrl+shift+k" }
```

`keys.unbind` takes `{ "id": "toggle" }`, or `{}` for all of the plugin's shortcuts. When a plugin stops, its shortcuts stop working and the keys go to Discord again; a plugin that starts again binds them again.

Shortcuts are written as modifiers and a key joined by `+`, in any case: `Ctrl` (or `Control`), `Alt` (or `Option`), `Shift`, `Super` (or `Meta`, `Cmd`, `Command`, `Win`), and `Mod`, which is Command on macOS and Ctrl elsewhere. Keys are a single character, `F1` to `F24`, or a name such as `Enter`, `Escape`, `Space`, `Tab`, `Backspace`, `Delete`, `Home`, `End`, `PageUp`, `PageDown`, `Up`, `Down`, `Left`, `Right`, `Plus` or `Comma`. `Ctrl++` is Ctrl and the plus key.

### Every key

`keys.down` is a filter on every key pressed in Discord's window. The payload is the same object `keys.bind` answers with. Keep it to let the key through, or drop it to keep it from Discord. A plugin has 50 ms to answer before the key goes on. Keys a plugin bound with `keys.bind` and keys Cinder presses don't reach it.

### Pressing keys

`keys.run` presses a shortcut in Discord's window, as if someone pressed it: `{ "keys": "Mod+K" }`. It answers `{}`. It works once the pointer has moved over Discord's window or a key was pressed there, which is how Cinder finds the window's input.

`search.switcher` opens the quick switcher, and `search.open` the message search. Both take `{}` and press Mod+K and Mod+F with `keys.run`.

## The window

`window.title` is a filter on the window's title. The payload is `{ "title": "#general | My Server" }`. Replace it to show another title (at most 1000 bytes), or drop it to keep the title as it was.

`window.get` takes `{}` and gives `{ "title": "#general | My Server", "focused": true, "fullscreen": false }`. `title` is the one Discord set, before any `window.title` filter.

`window.set` takes `{ "action": "focus" }`, with `focus`, `minimize`, `maximize` or `fullscreen`, which switches full screen on or off. It answers `{}`.

Both work once Discord has set the window's title, which it does as it starts.

## Links

`links.open` is a filter on every link Discord opens through its own link handling: `discord://` links from the system or a second launch, and the links its pages open. The payload is `{ "url": "discord://-/channels/@me/1100000000000000001" }`. Replace it to open another link, or drop it to open nothing. A replacement is an `https://`, `http://` or `discord://` link of at most 2000 bytes with no spaces or backslashes; with any other, the link opens as it was. Links opened with `nav.open` don't reach it.

## Notifications

`notify.show` shows a desktop notification from Discord: `{ "title": "Done", "body": "The upload finished" }`. `title` is required, at most 200 bytes; `body` is at most 2000 bytes. It answers `{}`.

It uses `notify-send` on Linux and the BSDs, a toast through PowerShell on Windows, and `osascript` on macOS. The title and body reach these in the environment, never in a command line a shell reads.

## For other areas

- Five hooks feed the area. native/app_locate.calx finds them and explains how: the window's set-title function, GPUI's input closure, Phoenix's link opener, its open-channel function and a start-up function that hands over the App. `make atlas` and `rg` in docs/plugins/atlas find them by name.
- Main-thread work goes through native/dispatch.calx's `CALL` job, as theme's does.
- The area's state lives in a small C cell (native/app_core.c) until `std.memory.Global` is in the installed Calx.
- `make test-app` runs the unit tests. native/app_test.calx feeds the hooks fake register contexts and events, with a stand-in plugin on the bus, so nothing needs Discord.
- `CINDER_APP_TRACE=1` logs titles, links, channels and the first 12 key events to native.log. `CINDER_APP_BUS` sends Linux notifications to another D-Bus session, for tests.
