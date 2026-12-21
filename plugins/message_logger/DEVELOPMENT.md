# Message Logger

## Chat behavior

- Deleted messages stay in place with red text and a small "(deleted)" marker. Bulk deletes are kept too.
- Deleted wallpaper notices, call notifications and membership changes disappear normally. Older wallpaper notices are skipped when loading the log.
- Click "(deleted)" or right-click and choose Hide to fold a message. Click "Deleted message" to show it again. "Fold deleted messages" starts them folded.
- Click a grey picture to see it in colour. Click again to switch back. Other files and pictures that haven't been saved show their name and size.
- Right-click an edited message and choose Show Edits. Earlier versions appear under it, newest first, with the time each was replaced. Click Hide to close them.
- Remove from Log in the message's menu takes a message out of the log. A deleted message then disappears from the channel.
- A message that mentioned you and was deleted, or edited so the mention went, is a ghost ping. You get a toast saying who and where.
- Log messages in a channel's, server's or user's menu turns logging off and on for it. A thread follows its channel.

## The log

The plugin's settings page has the whole log, newest first, 20 at a time:

- Each entry is one line: who, where, when and the start of its text, red when it was deleted. Click it to unfold it.
- An unfolded entry has its full text, its pictures, its attachments with Save, its earlier versions, Jump (opens the message in Discord), More from (the user), More in (the channel or server), and Remove.
- Filter by kind (all, deleted, edited, ghost pings) and by time (24 hours, 7 days, 30 days), and search the text, earlier versions, file names and author names.
- Export saves what the filters show as JSON lines in Downloads, in files of up to 2.5 MiB.
- Clear log asks first, then empties it.
- Ignored users, channels and servers are listed with Remove.

## Settings

| Setting | Default |
| --- | --- |
| Keep deleted messages | On |
| Fold deleted messages | Off |
| Keep edit history | On |
| Tell me about ghost pings | On |
| Ignore bots | On |
| Ignore your own messages | Off |
| Ignored users, channels, servers | None (the menus set these too) |
| Log size (MiB) | 32 (4 to 64; the oldest go first when it's full) |
| Keep messages for | Forever (or 1, 7, 30, 90 days, 1 year) |
| Save attachments of deleted messages | On |
| Attachments size (MiB) | 512 (64 to 4096; the oldest go first) |

## What it can keep

A delete only identifies the message. The plugin remembers incoming messages and attachment rows from loaded history, including files with no caption, in a shared cache of up to 20,000 messages or about 24 MiB. A message it never saw can't be recovered.

Files download on deletion, not while scrolling. If a link expires, a file exceeds 25 MiB or attachment saving is off, the log still shows its name, size and any caption. Link previews, other embeds and stickers aren't kept.

When Discord loads a page of chat history, the logger restores up to 100 saved deletions as individual messages in send order. Discord groups consecutive messages by author as usual. Nothing is reposted. Older entries without a saved avatar use the profile Discord has loaded.

## Storage

The log is in the plugin's data folder: `log/<n>/*.jsonl`, segments of JSON lines of about 64 KiB, and `media/<n>/` for attachments. Only segments that changed are written again, a tenth of a second after a change and the newest first. A start deletes attachments that no record names. Nothing is uploaded.

The log is held in memory, which takes about 4.5 times its size on disk: about 150 MiB for a full 32 MiB log. At start it is read in the background, newest first, so Discord isn't held up by a big log. With 100,000 messages the plugin starts in about 200 ms and has read the whole log after about 3.5 s. Logs from version 1 are moved to this format on the first start.

## Permissions

| Permission | Why |
| --- | --- |
| `gateway.intercept` | Stops a delete reaching Discord, so the message stays on screen |
| `messages.read` | Reads a deleted message, and each edit with the text before it |
| `state.read` | Your user ID and roles (for ghost pings), and channel, server and user names |
| `ui.mount` | Deleted messages and earlier versions in the chat, menu items and the settings page |
| `ui.toast` | Ghost ping and export toasts |
| `nav.open` | Jump |
| `files.save` | Save and Export, to Downloads |
| `media.fetch` | Saving attachments of deleted messages |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/message_logger.wasm plugins/message_logger/plugin.calx
cp plugins/message_logger/plugin.toml ~/.config/cinder/plugins/message_logger.toml
cp build/message_logger.wasm ~/.config/cinder/plugins/message_logger.wasm
cinder --enable message_logger
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

`make test-message-logger` runs the unit tests, then the plugin in the plugin host with the state cache, fed gateway messages (tests/message_logger_e2e.calx). Nothing reaches Discord. It includes a restart with a 100,000-message log and checks that every filter answers within 25 ms.

How it draws in the chat: [ui.md](https://github.com/ellipog/cinder/blob/main/docs/plugins/ui.md#mount-points) (`ui.message_body` and `ui.message_accessory`).
