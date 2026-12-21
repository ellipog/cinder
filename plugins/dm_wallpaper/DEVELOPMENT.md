# DM Wallpapers

## Editor behavior

- The picture button at the right of the message box opens your five most recently saved pictures. Use + to add an image.
- Choose Adjust to drag the image, change zoom or opacity, and preview the crop at the chat's current size, 3:4, 4:3, 16:9 or 21:9. Switching previews doesn't change the saved image.
- Zoom ranges from 10% to 400%. Below 100%, choose Solid, Gradient, Theme or Blur for the edges. Blur needs a PNG or JPEG up to 8,388,608 pixels. Other pictures can still use the color fills.
- Open Message style for Grouped, Separate, Two sides, Rows, Fade, Glass or No style. Message opacity is separate from wallpaper opacity. For all except Fade and No style, choose where names go and whether to tint your messages.
- Message settings belong to the chat. Picking a recent picture reuses its crop and edge fill but keeps the current chat's message settings.
- Click outside or press Escape to hide a draft. The picture button reopens it. Cancel discards it.
- Save to chat shares the wallpaper. Until then the preview stays private, even after a restart. Remove clears the wallpaper for everyone after confirmation.
- A change or removal shows as a status line with the person's name and a small preview when available.
- Anyone in the DM with the plugin can change or remove the wallpaper, and the newest change wins.
- PNG, JPEG, GIF or WebP, at most 10 MB and 8,192 pixels a side. A GIF's frames together are at most 64 million pixels.
- Server channels are left alone.

## Settings

| Setting | Default |
| --- | --- |
| Show wallpapers | On |

## Where it's kept

The pictures are in `~/.config/cinder/data/dm_wallpaper/files/walls/`. The plugin keeps originals used by a DM, a draft or the five recent pictures. It keeps small PNG and JPEG previews for up to 64 recent notices in `files/previews/`. GIF, WebP and oversized images only have a preview while active.

## How it works

Discord carries the wallpaper. No other server is involved, and nothing is sent until you save or remove one.

- Save sends a silent message to the DM with the picture as a spoilered attachment and the line "changed the chat wallpaper with DM Wallpapers". Remove sends "removed the chat wallpaper".
- `cinder-wallpaper.<look>.<ext>` carries the crop and opacity, optionally followed by edge, message style, strength and tint, then name placement, three palette indices and blur amount. Existing four-field crops still work. Each client supplies its own chat surface color.
- People with the plugin see these messages as status lines: the plugin takes the link and the picture out before Discord shows them. Cinder users without the plugin see the line with an install card for it, and everyone else sees the line, the link and the spoilered picture.
- The crop is a point and a zoom, not pixels, so the same part of the picture stays in view in any window shape and on any device.
- Each DM opens with its saved picture, even if the original message is outside the loaded history. On first open after a restart, the plugin checks for changes made while Discord was closed.
- When a wallpaper changes, the old one stays up while Discord decodes the new one, so the chat is never bare. Once Discord is ready, every DM's wallpaper goes to Cinder, so it's drawn with the DM's first frame.
- Cinder copies, checks and uploads the pictures. Their bytes don't pass through the plugin, which would hold up the chat. Cinder 0.3.0 and older can't do that, so there a picture you pick is at most 3 MB.
- If the local picture is missing, the plugin tries to download it again. An invalid or unavailable replacement leaves the last working picture in place. Removing the wallpaper or deleting its current message clears it.

## Permissions

| Permission | Why |
| --- | --- |
| `files.open`, `files.upload` | Picking a picture and sending it to the DM |
| `discord.request` | Sending a removal, checking for missed changes and refreshing an expired picture link |
| `media.fetch` | Downloading the pictures from Discord's CDN |
| `gateway.intercept`, `http.intercept` | Reading the wallpaper messages and showing them as status lines |
| `state.read` | Telling DMs from server channels, and knowing your own messages |
| `ui.mount` | The wallpaper, picker, editor, status lines and composer button |
| `ui.toast` | Errors |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/dm_wallpaper.wasm plugins/dm_wallpaper/plugin.calx
cp plugins/dm_wallpaper/plugin.toml ~/.config/cinder/plugins/dm_wallpaper.toml
cp build/dm_wallpaper.wasm ~/.config/cinder/plugins/dm_wallpaper.wasm
cinder --enable dm_wallpaper
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

`make test-dm_wallpaper` runs the unit tests, then the plugin in the plugin host against a fake Discord (tests/dm_wallpaper_e2e.calx). Nothing reaches Discord. It also measures how long a 10 MB picture and a long page of messages keep the plugin busy, and fails when that's too long.

How it draws in the chat: [ui.md](https://github.com/ellipog/cinder/blob/main/docs/plugins/ui.md#mount-points) (`ui.chat_background`, `ui.chat_panel` and `ui.message_body`).
