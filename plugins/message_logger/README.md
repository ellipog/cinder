# Message Logger

Keeps messages that get deleted, every earlier version of edited ones, and the attachments of deleted ones. Everything stays on this computer.

## In Discord

- A deleted message stays where it was, with "Deleted" under it in muted text. Bulk deletes are kept too.
- An edited message gets a button under it, such as "2 edits". It opens each earlier version with when it was replaced. Show edits in the message's menu does the same.
- A message that mentioned you and was deleted, or edited so the mention went, is a ghost ping. You get a toast saying who and where.
- Remove from log in the message's menu takes a message out of the log.
- Log messages in a channel's, server's or user's menu turns logging off and on for it. A thread follows its channel.

## The log

The plugin's settings page has the whole log, newest first, 20 at a time:

- Filter by kind (all, deleted, edited, ghost pings) and by time (24 hours, 7 days, 30 days), and search the text, earlier versions, file names and author names.
- Each entry has Jump (opens the message in Discord), its earlier versions, its attachments with Save, More from (the user), More in (the channel or server), and Remove.
- Export saves what the filters show as JSON lines in Downloads, in files of up to 2.5 MiB.
- Clear log asks first, then empties it.
- Ignored users, channels and servers are listed with Remove.

## Settings

| Setting | Default |
| --- | --- |
| Keep deleted messages | On |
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

A delete only says which message went, so the plugin keeps the text from what it saw before: messages Discord loaded, and the newest 20,000 messages that came in while Discord was open, in any channel. A message it never saw can't be recovered. An attachment is saved when its message is deleted, while Discord's link to it still works, and files over 25 MiB aren't saved.

A deleted message stays on screen until Discord loads the channel again, such as after a restart. It stays in the log.

## Storage

The log is in the plugin's data folder: `log/<n>/*.jsonl`, segments of JSON lines of about 64 KiB, and `media/<n>/` for attachments. Only segments that changed are written again. Nothing is uploaded.

The log is held in memory, which takes about 4.5 times its size on disk: about 150 MiB for a full 32 MiB log. At start it is read in the background, newest first, so Discord isn't held up by a big log. With 100,000 messages the plugin starts in about 200 ms and has read the whole log after about 3.5 s. Logs from version 1 are moved to this format on the first start.

## Permissions

| Permission | Why |
| --- | --- |
| `gateway.intercept` | Stops a delete reaching Discord, so the message stays on screen |
| `messages.read` | Reads a deleted message, and each edit with the text before it |
| `state.read` | Your user ID and roles (for ghost pings), and channel, server and user names |
| `ui.mount` | The marks under messages, menu items and the settings page |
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
