# Translator

## Defaults

Mentions, channels, emoji, links, code, timestamps and commands stay as they are, and only the text between them goes to the service.

| Setting | Default |
| --- | --- |
| Read in | English |
| Translated messages | Source and Show original |
| Translate on send | Off |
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
| `messages.show` | Puts the translation in place of a message's text, on your screen |
| `state.read` | Finds the server a channel is in, for the language it sends in |
| `ui.mount` | The menu items and the button by the message box |
| `ui.toast` | Says when something fails, and what a chat sends in after a change |

How `messages.show` works: https://github.com/ellipog/cinder/blob/main/docs/plugins/ui.md#capabilities

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/translator.wasm plugins/translator/plugin.calx
cp plugins/translator/plugin.toml ~/.config/cinder/plugins/translator.toml
cp build/translator.wasm ~/.config/cinder/plugins/translator.wasm
cinder --enable translator
```

`cinder --enable` lists the plugin's permissions and asks before turning it on.

Or run it in dev mode: `cinder-dev plugins/translator`.

`make test-translator` builds it and runs it in the plugin host with the state cache, against a fake LibreTranslate on 127.0.0.1 (tests/translator_e2e.calx). Nothing reaches Discord or a real service.
