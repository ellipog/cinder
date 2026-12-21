# Media

Media covers what Discord shows in messages (images, attachments, embeds and links), saving and opening files, uploading files the way Phoenix does, the clipboard, and downloading Discord's media without a browser's CORS rules.

| Name | Kind | Status |
| --- | --- | --- |
| `menu.image`, `menu.attachment`, `menu.link` | points (ui's menu mounts) | Works. Media reads what the menu was opened on; ui draws the items |
| `files.save` | capability | Works on Linux. Windows and macOS are written but untested |
| `files.open` | capability | Works on Linux. Windows and macOS are written but untested |
| `files.upload` | capability | Works against a local fake Discord. Not yet sent to the real one |
| `clipboard.read`, `clipboard.write` | capabilities | Works on Wayland. X11, Windows and macOS are written but untested |
| `media.fetch` | capability | Works |
| `media.thumbnail` | capability | Works |
| `media.image` | point | Runs inside the network area's request hook. Not checked in Discord |

Changing how GIFs autoplay isn't done. Phoenix decides it in its image code and in an account setting, and neither has a safe hook yet.

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `files.save` | Save files to your Downloads folder, or where you choose | Medium |
| `files.open` | Ask you for files and read the ones you pick | Medium |
| `files.upload` | Upload files and send them as messages from your account | High |
| `clipboard.read` | Read what you copied | High |
| `clipboard.write` | Replace what you copied | Medium |
| `media.fetch` | Download images and files from Discord's servers | Medium |
| `media.display` | Change or block images before Discord loads them | Medium |

The menu points need ui's `ui.mount` (see [ui.md](ui.md)).

## What a menu was opened on

When someone right-clicks a message, media reads what was under the pointer from Phoenix's message menu, and ui asks plugins subscribed to the matching points for menu items. A click on an image attachment reaches both `menu.image` and `menu.attachment`. An embed's image reaches `menu.image`. A link reaches `menu.link`.

The context for `menu.image` and `menu.attachment`:

```json
{
  "url": "https://cdn.discordapp.com/attachments/1100000000000000001/1100000000000000003/photo.jpg?ex=...&is=...&hm=...",
  "proxy_url": "https://media.discordapp.net/attachments/1100000000000000001/1100000000000000003/photo.jpg?ex=...&is=...&hm=...",
  "message_id": "1100000000000000002",
  "channel_id": "1100000000000000001",
  "kind": "attachment",
  "id": "attachment:1100000000000000003",
  "attachment_id": "1100000000000000003",
  "filename": "photo.jpg",
  "content_type": "image/jpeg",
  "description": "2160x2880 (2 MB)",
  "width": 2160,
  "height": 2880,
  "size": 1090363,
  "urls": ["..."]
}
```

- `kind` is `attachment` or `embed`.
- For an attachment, `url` is the file on Discord's CDN. For an embed, `url` is the image's own address on its site, and `proxy_url` is Discord's copy of it. Use `proxy_url` to download an embed's image.
- `attachment_id`, `filename`, `content_type`, `description`, `width`, `height` and `size` are there only when Phoenix knows them. `description` is the text Discord shows under a file, not alt text.
- `urls` lists every address Phoenix holds for the media, including the sized previews.

The context for `menu.link`:

```json
{ "url": "https://example.com/page", "message_id": "1100000000000000002", "channel_id": "1100000000000000001" }
```

A menu item and its click work as [ui.md](ui.md) describes. The click event carries the context above under `context`.

[examples/plugins/save_image](../../examples/plugins/save_image/plugin.calx) adds Save image to an image's menu and saves it with `files.save`:

```toml
abi = 3
permissions = ["ui.mount", "ui.toast", "files.save"]
points = ["menu.image"]
```

```calx
@export_c("cinder_filter")
fn on_filter(point: i32, json: i32) -> i32 {
    let e = event(point, json)
    if e.name != "menu.image" {
        return KEEP
    }
    return contribute(menu_item("Save image", "save").icon("Download"))
}
```

Its click handler passes `url`, or `proxy_url` for an embed, and `filename` to `files.save`, then shows a toast. It shows the toast with `ui.toast` rather than in its answer, because a download can take longer than the menu waits.

## Capabilities

Each takes one JSON object and gives one back. Errors are one line. Bytes go both ways as base64.

### `files.save`

Saves a download or bytes as a file. With no dialog it goes to the Downloads folder under a free name (`photo (1).png` when `photo.png` exists).

```json
{ "url": "https://cdn.discordapp.com/attachments/.../photo.jpg?ex=...", "filename": "photo.jpg" }
{ "data": "aGVsbG8=", "filename": "hello.txt", "dialog": true, "title": "Save note" }
```

```json
{ "path": "/home/me/Downloads/photo.jpg", "size": 1090363 }
{ "path": null }
```

- Give one of `url`, `data` or `file`. `file` is a path in the plugin's own files folder, the one `files.read` reads, such as `media/42.png`; the file is copied, so it can be bigger than `data` could carry.
- `url` must be `https` on `cdn.discordapp.com`, `cdn.discord.com` or `*.discordapp.net`. For files from other sites, download them with `network.fetch` and pass `data`.
- `filename` is optional with `url`; the URL's last part is used. It's cleaned to a single file name: no folders, no control characters, no leading dots, at most 200 bytes.
- `dialog: true` asks where to save, starting in Downloads. `path` is `null` when the person cancels.
- Downloads follow no redirects, connect only to public addresses, and send no token or cookies.

### `files.open`

Asks for files and gives their paths. With `read`, it gives their bytes too.

```json
{ "title": "Pick images", "multiple": true, "filters": [{ "name": "Images", "patterns": ["*.png", "*.jpg"] }], "read": true, "max_bytes": 10485760 }
```

```json
{ "paths": ["/home/me/a.png"], "files": [{ "path": "/home/me/a.png", "name": "a.png", "size": 1268, "data": "iVBORw0..." }] }
```

- `paths` is empty when the person cancels.
- `folders: true` picks folders instead. Folders aren't read.
- `max_bytes` caps all files together: 25 MiB unless given, at most 100 MiB.

With `into`, a folder in the plugin's own files folder such as `pictures`, each picked file is copied there instead of coming back as `data`, so a big file never crosses into the plugin's memory. `into` wins over `read` and `max_bytes`.

```json
{ "title": "Pick images", "into": "pictures" }
```

```json
{ "paths": ["/home/me/a.png"], "files": [{ "path": "/home/me/a.png", "name": "a.png", "size": 1268, "file": "pictures/5f2b....png", "image": { "type": "png", "width": 256, "height": 256, "frames": 1 } }] }
```

- `file` is named for the file's bytes, so picking the same file again gives the same name. Pass it to `files.upload`, or draw it as `files:pictures/5f2b....png`.
- `image` is what the file's headers say: `type` is `png`, `jpeg`, `gif` or `webp`, and `frames` is over 1 when it moves. It's `null` for anything else.
- A file is at most 16 MiB. One that's empty or bigger fails the call.
- Cinder 0.3.0 and older don't know `into`: they give what `read` asks for, and no `file`.

### `files.upload`

Uploads files to a channel and sends them as one message, through Phoenix's own upload path: Discord gives a slot on its file store for each file, the bytes go there, then the message names them. Voice messages and spoilers work.

```json
{
  "channel_id": "1100000000000000001",
  "files": [{
    "data": "T2dnUw...",
    "filename": "voice-message.ogg",
    "content_type": "audio/ogg",
    "spoiler": false,
    "duration_secs": 2.375,
    "waveform": "AAAA..."
  }],
  "content": "",
  "flags": 8192,
  "reply_to": "1100000000000000002"
}
```

```json
{ "message_id": "1100000000000000004", "channel_id": "1100000000000000001", "attachments": [{ "id": "...", "url": "https://cdn.discordapp.com/...", "filename": "voice-message.ogg" }] }
```

- 1 to 10 files. Each has `data` (base64), or `file`, a path in the plugin's own files folder such as `pictures/a.png`, at most 16 MiB. A plugin passes at most 4 MiB of text at once, so `data` holds about 3 MB; use `file` for more. Cinder 0.3.0 and older know only `data`, and answer `upload failed: a file has no data` without sending anything.
- `path` works only when Cinder itself calls, never for plugins.
- `spoiler: true` adds the `SPOILER_` prefix Discord uses.
- `duration_secs` and `waveform` go to Discord as given. A voice message is one Ogg Opus file, `flags: 8192` and empty `content`.
- `flags` is the message's flags, sent only when not 0. `reply_to` makes it a reply in the same channel.
- Discord's API calls go through the network area's `discord.request`, which adds the token. Every request, including the upload of the bytes, runs through the `http.request` filter first, so a plugin can cancel it before anything leaves.
- The bytes go only to Discord's file store, `https://discord-attachments-uploads-prd.storage.googleapis.com/`. Any other `upload_url` fails the upload. Tests that set `CINDER_DISCORD_API` to `http://127.0.0.1` or `http://localhost` may upload to this machine.
- Errors start with `upload failed: `, such as `upload failed: Discord answered 413 to the upload request` or `upload failed: cancelled by a plugin`.

### `clipboard.read`

```json
{ "type": "text" }
{ "type": "image", "max_bytes": 10485760 }
{ "type": "types" }
```

```json
{ "type": "text/plain", "text": "hello" }
{ "type": "image/png", "data": "iVBORw0..." }
{ "type": null }
{ "types": ["text/plain", "image/png"] }
```

An image comes as PNG when the clipboard has PNG, else as the first image type it has. `type` is `null` when there's no text or image.

### `clipboard.write`

```json
{ "text": "hello" }
{ "image": "iVBORw0...", "type": "image/png" }
```

Gives `{}`. On Windows and macOS an image must be PNG.

### `media.thumbnail`

With `media.fetch` permission, pass `{ "file": "walls/photo.jpg" }` from the plugin's files folder. The result is `{ "data": "<base64 PNG>" }` at most 48 by 32 pixels. Add `"blur": true` for a blurred backdrop up to 160 by 160 pixels instead. The optional `radius` is 0 to 16 pixels, default 7. PNG and JPEG inputs are limited to 10 MiB and 8,388,608 pixels. Use `host.start` to decode off the plugin thread. No network request is made.

### `media.fetch`

Downloads from Discord's CDN or media proxy, outside the plugin's sandbox, so CORS doesn't apply.

```json
{ "url": "https://cdn.discordapp.com/embed/avatars/0.png", "max_bytes": 1048576 }
```

```json
{ "status": 200, "content_type": "image/png", "size": 1268, "data": "iVBORw0..." }
```

The same hosts as `files.save`. `max_bytes` is 25 MiB unless given, at most 100 MiB; a longer body fails. Any status is an answer.

With `file`, a path in the plugin's own files folder such as `media/42.png`, a 200's body is written to that file instead of coming back as `data`, so a big file never crosses into the plugin's memory. Its folders are made as needed, and any other status writes nothing.

```json
{ "url": "https://cdn.discordapp.com/attachments/.../photo.jpg?ex=...", "file": "media/42" }
```

```json
{ "status": 200, "content_type": "image/jpeg", "size": 1090363, "image": { "type": "jpeg", "width": 2160, "height": 2880, "frames": 1 } }
```

`image` is what the file's headers say, as for [`files.open`](#filesopen) with `into`, or `null` when it isn't a picture. Check it before drawing a picture someone sent. Cinder 0.3.0 and older leave it out.

## Points

### `media.image`

Permission `media.display`. A filter, run for Phoenix's own requests to Discord's media hosts (`cdn.discordapp.com`, `media.discordapp.net`, `images-ext-*.discordapp.net`) before the general `http.request` filter.

```json
{ "url": "https://media.discordapp.net/attachments/.../photo.jpg?format=webp&width=400&height=533", "kind": "image", "ext": "jpg" }
```

Return it with a different `url` to load that instead, or `null` to block it, which Discord shows as an image that failed to load. A new `url` must be on the same hosts, or the original is kept.

## Platforms

| | Linux | Windows | macOS |
| --- | --- | --- | --- |
| Save and open dialogs | xdg desktop portal over D-Bus | WinForms through PowerShell | AppleScript |
| Clipboard | `wl-copy`/`wl-paste` on Wayland, `xclip` on X11 | WinForms through PowerShell | `pbcopy`, `pbpaste`, AppleScript |
| Downloads folder | `XDG_DOWNLOAD_DIR`, else `~/Downloads` | `%USERPROFILE%\Downloads` | `~/Downloads` |

On Linux the dialog is the desktop's own, through `org.freedesktop.portal.FileChooser`. The clipboard needs `wl-clipboard` or `xclip` installed. What a Windows or macOS dialog shows is passed to its script in environment variables, never in the script's text.

## Limits

- `files.open`, `clipboard.read` and `media.fetch` give at most 100 MiB of bytes in one answer.
- `files.save` downloads take up to 30 minutes; `media.fetch` up to 60 seconds.
- Dialogs wait up to 30 minutes for an answer.

## Testing

`make test-media` runs media's unit tests, then runs the Save image example in the plugin host with an empty config folder: it adds its menu item, saves Discord's default avatar from its CDN on a click, and is refused a file from another site. It needs the internet, so it isn't part of `make test`.

The upload test in native/media.calx sends to a local fake Discord. `make test-media` runs it with `CINDER_DISCORD_API=http://127.0.0.1/api/v9`, so the upload may go to this machine. It checks the three requests of an upload and, with a plugin dropping the upload of the bytes at `http.request`, that only the first request reached it, so neither the file nor the message left.
