# translator

Translates messages and what you send.

- Translate in a message's menu shows the translation under the message, with the language it came from and a Hide button. Hide translation in the menu does the same as Hide. Where Discord doesn't draw under messages, the translation shows in a toast.
- The button by the message box opens a menu: Translate what I send, the language to send in, and the language messages are translated into.
- With Translate what I send on, each message you send goes out in the language you picked. Discord shows your text while it's translated, then the translation once Discord has it. A message already in that language goes as you wrote it. If the service fails, the message isn't sent: Discord shows it as failed, with its retry, and a toast says why.

Mentions, channels, emoji, links, code, timestamps and commands stay as they are, and only the text between them goes to the service. Translations under messages last until Discord restarts.

| Setting | Default |
| --- | --- |
| Translate messages into | English |
| Translate what I send | Off |
| Send in | English |
| Translate with | Google Translate |
| DeepL key | None |
| LibreTranslate server | https://libretranslate.com |
| LibreTranslate key | None |

## Services

- **Google Translate** needs no key or account. It's fast and covers every language here, but it's Google's free endpoint rather than its paid API, so Google could limit or change it.
- **DeepL** needs a key from a DeepL API account (the free plan's keys end in `:fx`). It often reads more naturally, but doesn't have Catalan, Croatian, Hindi, Icelandic, Persian or Serbian.
- **LibreTranslate** is open source and can run on your own computer: set the server to `http://localhost:5000`. libretranslate.com needs a key.

## Permissions

| Permission | Why |
| --- | --- |
| `network.fetch` | Sends the text to the service: translate.googleapis.com, api-free.deepl.com, api.deepl.com, libretranslate.com, or LibreTranslate on this computer |
| `messages.read` | Reads the text of the message you translate |
| `messages.change` | Puts the translation in place of what you send |
| `ui.mount` | The menu items, the button by the message box and the translations under messages |
| `ui.toast` | Says when something fails |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/translator.wasm examples/plugins/translator/plugin.calx
cp examples/plugins/translator/plugin.toml ~/.config/cinder/plugins/translator.toml
cp build/translator.wasm ~/.config/cinder/plugins/translator.wasm
cinder --enable translator
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

Or run it in dev mode: `cinder-dev examples/plugins/translator`.

`make test-translator` builds it and runs it in the plugin host with the state cache, against a fake LibreTranslate on 127.0.0.1 (tests/translator_e2e.calx). Nothing reaches Discord or a real service.
