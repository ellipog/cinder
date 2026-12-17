# relative_time

Adds **Copy relative time** to the message, user, channel and server context menus. It copies Discord's relative timestamp (`<t:SECONDS:R>`) for when the item was made, worked out from its ID.

This folder is the plugin's source as the store takes it: `plugin.toml`, `plugin.calx` and this README. The builder provides `sdk.calx`.

```sh
cinder dev build examples/plugins/relative_time
cinder publish examples/plugins/relative_time
```
