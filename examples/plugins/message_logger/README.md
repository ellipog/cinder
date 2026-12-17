# message_logger

Keeps messages that get deleted, and the earlier text of edited ones, on this computer.

- A deleted message stays where it was, marked Deleted.
- An edited message gets a button under it, such as "2 edits", that shows each earlier version and when it was replaced. Show edits in the message's menu opens the same list and shows the text before the last edit in a toast.
- Remove from log in the message's menu takes a message out of the log.
- Log messages in a channel's or a server's menu turns logging off and on there. A thread follows its channel.
- The plugin's settings page shows the log's size, the newest 25 messages in it with their earlier versions, and clears it.

| Setting | Default |
| --- | --- |
| Keep deleted messages | On |
| Keep edit history | On |
| Ignore bots | On |
| Ignore your own messages | Off |
| Ignored channels, Ignored servers | None (the channel and server menus set these too) |
| Log size (MiB) | 4 (1 to 16; when it's full, the messages logged first go first) |

It can only keep a message Discord had loaded when it was deleted or edited. A deleted message stays on screen until Discord restarts, and after that it's on the settings page. Discord doesn't draw the marks under messages yet (`ui.message_accessory` in [docs/plugins/ui.md](../../../docs/plugins/ui.md)), so for now the settings page and the toast are where you see what was logged.

The log is files in the plugin's data folder, one per message. Clearing it deletes them.

## Permissions

| Permission | Why |
| --- | --- |
| `gateway.intercept` | Stops a delete reaching Discord, so the message stays on screen |
| `messages.read` | Reads the deleted message, and each edit with the text before it |
| `state.read` | Your user ID, and the channel names and servers the log shows |
| `ui.mount` | The marks, menu items and settings page |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/message_logger.wasm examples/plugins/message_logger/plugin.calx
cp examples/plugins/message_logger/plugin.toml ~/.config/cinder/plugins/message_logger.toml
cp build/message_logger.wasm ~/.config/cinder/plugins/message_logger.wasm
cinder --enable message_logger
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

Or run it in dev mode: `cinder-dev examples/plugins/message_logger`.

`make test-message-logger` builds it and runs it in the plugin host with the state cache, feeding it gateway messages (tests/message_logger_e2e.calx). Nothing reaches Discord.
