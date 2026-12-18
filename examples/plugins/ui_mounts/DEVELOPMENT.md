# Test controls by location

| Point | Adds |
| --- | --- |
| `menu.message` | "UI test: message", and "UI test: checked", a checkbox item |
| `menu.user`, `menu.channel`, `menu.server`, `menu.link` | "UI test: user", "UI test: channel", ... |
| `menu.image`, `menu.attachment` | "UI test: image" and "UI test: attachment"; their toasts name the file |
| `ui.composer_button` | A microphone button that turns into an end-call button and back |
| `ui.chat_panel` | The microphone opens a delay flyout with a back button, manual/auto selector, millisecond slider and searchable presets. Dragging previews the delay, releasing saves it. |
| `ui.message_accessory` | An inline timer badge on fixture message 2, otherwise a line of text and a button that counts its clicks |
| `ui.message_toolbar`, `ui.channel_header` | A button |
| `ui.user_popout` | A heading and a button |
| `ui.member_list` | A button |
| `ui.settings` | A button and a masked field under the manifest settings |

Every click shows a toast saying what was clicked. The manifest declares one setting of each kind, so its settings page has every control.

Build and test it from the repository root:

```sh
make test-ui
```

That builds `build/ui_mounts.wasm` and runs it in the plugin host outside Discord (tests/ui_e2e.calx). To try it in Discord, copy `manifest.toml` to `<config>/plugins/ui_mounts.toml` and the module to `<config>/plugins/ui_mounts.wasm`, and turn it on under `[plugins]` in `native.toml`.
