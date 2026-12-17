# translate

Translates messages with a [LibreTranslate](https://github.com/LibreTranslate/LibreTranslate) server, per conversation:

- What you receive, live and in the history Discord loads, is shown in your language.
- What you send, and your edits, can go out in their language. Their language is detected from their messages, or set on the settings page.
- The original stays one click away: "Show original" in the message menu, and under the message.

Right-click a message or a conversation for "Translate conversation" and "Translate what I send". "Translate message" translates one message anywhere. The plugin's settings page lists the conversations you've set, with their language and yours.

| Setting | Default |
| --- | --- |
| LibreTranslate server | `http://localhost:5000` |
| API key | none |
| Your language | English |
| Translate every conversation | off |
| Translate what I send | off (when on, conversations you turn on translate what you send too) |

## The server

Texts go only to the server you set. To run one on this computer:

```sh
pip install libretranslate
libretranslate --load-only en,nb
```

A hosted server needs its host added to `hosts` in `translate.toml` in Cinder's plugins folder, such as `hosts = ["localhost", "127.0.0.1", "translate.example.com"]`. Other than `localhost` and `127.0.0.1`, Cinder only lets plugins reach public addresses, so a server elsewhere on your network is refused.

Discord doesn't let you type in a plugin's text settings yet. Until it does, set `server` and `api_key` in `data/translate/settings.json` in Cinder's folder (`~/.config/cinder` on Linux):

```json
{ "server": "https://translate.example.com", "api_key": "..." }
```

## How it works

A translation takes longer than Cinder lets a plugin hold up Discord, so the plugin never waits for the server while Discord does:

- A message it has translated before is translated in place, at once.
- A new message is translated right after and shown under the message, and translated in place when Discord loads the conversation again. Cinder doesn't draw text under messages yet, so for now "Show translation" in the message menu shows it.
- A message you send is held back, translated, and sent again, otherwise unchanged. The same text sent again goes out at once.

Requests to the server and to Discord run one at a time, apart from the plugin ([calls that don't wait](../../../docs/plugins/host.md#calls-that-dont-wait)). While one runs, the plugin still sees every message that comes and everything you send.

Translations are kept per conversation (`cache/<channel id>.json` in the plugin's files), so a conversation's texts aren't sent to the server twice. "Clear saved translations" on the settings page deletes them.

Links, code, mentions, custom emoji and timestamps are never sent to the server and come back unchanged.

| Permission | For |
| --- | --- |
| `network.fetch` | Asking the server |
| `gateway.intercept` | Translating live messages |
| `http.intercept` | Translating loaded history, and holding back what you send |
| `discord.request` | Sending held-back messages, and reading a conversation's last messages when you turn it on |
| `ui.mount`, `ui.toast` | The menu items, the text under messages, the settings page, and notices |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/translate.wasm examples/plugins/translate/plugin.calx
cp examples/plugins/translate/plugin.toml ~/.config/cinder/plugins/translate.toml
cp build/translate.wasm ~/.config/cinder/plugins/translate.wasm
cinder --enable translate
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

Or run it in dev mode: `cinder-dev examples/plugins/translate`.

`make test-translate` builds it and runs it in the plugin host against a fake LibreTranslate and a fake Discord (tests/translate_e2e.calx).
