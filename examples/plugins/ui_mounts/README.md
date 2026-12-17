# ui_mounts

Cinder's test plugin for the plugin UI ([docs/plugins/ui.md](../../../docs/plugins/ui.md)). It adds one thing at every mount point:

| Point | Adds |
| --- | --- |
| `menu.message` | "UI test: message", and "UI test: checked", a checkbox item |
| `menu.user`, `menu.channel`, `menu.server`, `menu.link` | "UI test: user", "UI test: channel", ... |
| `menu.image`, `menu.attachment` | "UI test: image" and "UI test: attachment"; their toasts name the file |
| `ui.composer_button` | A microphone button that turns into an end-call button and back |
| `ui.message_accessory` | A line of text and a button that counts its clicks |
| `ui.message_toolbar`, `ui.channel_header` | A button |
| `ui.user_popout` | A heading and a button |
| `ui.member_list` | A button |
| `ui.settings` | A button, under the controls Cinder draws for its settings |

Every click shows a toast saying what was clicked. The manifest declares one setting of each kind, so its settings page has every control.

Build and test it from the repository root:

```sh
make test-ui
```

That builds `build/ui_mounts.wasm` and runs it in the plugin host outside Discord (tests/ui_e2e.calx). To try it in Discord, copy `manifest.toml` to `<config>/plugins/ui_mounts.toml` and the module to `<config>/plugins/ui_mounts.wasm`, and turn it on under `[plugins]` in `native.toml`.
