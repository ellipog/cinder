# Hide Blocked Users

## Filter coverage

- Their messages and edits, live and in history, and in pins, search results, recent mentions and DM previews.
- Their typing, and their reactions, including in the list of who reacted.
- The quote of their message in other people's replies. The reply shows as an ordinary message.
- The first message of a thread started from one of their messages, which is a copy of theirs.
- Their messages Discord saved on this computer before you blocked them, or before the plugin was on. These go the next time Discord starts.

Your own messages and everyone else's stay as they are, except for the quote in a reply.

## Settings

| Setting | Default |
| --- | --- |
| Remove quotes of their messages from replies | On |
| Hide their reactions | On |
| Hide ignored users too | Off |

## Blocking and unblocking

- Blocking or unblocking someone works at once for new messages, with no restart.
- Messages already on screen stay as they are until Discord restarts.
- After you unblock someone, the next start clears the messages Discord saved on this computer, and each channel loads again from Discord with theirs in it.

## Not hidden

- The member list and voice channels.
- Threads and forum posts they started. Their messages inside are hidden.
- Mentions and unread marks from messages that came while Discord was closed.
- Reaction counts in messages that were already loaded. New reactions of theirs don't count.
- In a channel where nearly all recent messages are theirs, Discord may stop loading older messages, because the page it gets back is short.

## How it works

Who's hidden comes from your relationships in the state cache: type 2 is blocked, and `user_ignored` marks someone ignored. The plugin drops their gateway dispatches (`MESSAGE_CREATE`, `MESSAGE_UPDATE`, `TYPING_START`, `MESSAGE_REACTION_ADD` and `_REMOVE`) and filters Discord's answers to its requests at `http.response`.

A history page with fewer messages than Discord asked for can read as the start of the channel. So while anyone's hidden, a history request for fewer than 100 messages asks for 100, and the answer is cut back to the number first asked for once their messages are out. With nobody hidden, the plugin unsubscribes from all of these and Discord runs without it.

Discord draws a channel from the messages it saved on this computer before anything comes over the network, so the filters never see those. The plugin names who's hidden with `saved.hide_authors`, and Cinder removes their saved messages when Discord starts, before Discord reads them (see [network.md](https://github.com/ellipog/cinder/blob/main/docs/plugins/network.md#savedhide_authors)). When the list loses someone, Cinder clears the saved messages instead, since theirs were never saved.

## Permissions

| Permission | Why |
| --- | --- |
| `gateway.intercept` | Drops their messages, typing and reactions before Discord sees them, and has Cinder remove the ones Discord saved |
| `http.intercept` | Takes their messages out of history, pins, search and mentions |
| `state.read` | Who you've blocked or ignored, and when that changes |

## Installing

This folder is the plugin's source: `plugin.toml` and `plugin.calx`. To install it without the store, from the repository's root:

```sh
calx build --target wasm32 -o build/hide_blocked.wasm plugins/hide_blocked/plugin.calx
cp plugins/hide_blocked/plugin.toml ~/.config/cinder/plugins/hide_blocked.toml
cp build/hide_blocked.wasm ~/.config/cinder/plugins/hide_blocked.wasm
cinder --enable hide_blocked
```

`cinder --enable` lists the plugin's permissions and asks before turning it on. Or run it in dev mode: `cinder-dev plugins/hide_blocked`.

`make test-hide-blocked` builds it and runs it in the plugin host with the state cache, feeding it gateway messages and HTTP answers (tests/hide_blocked_e2e.calx). Nothing reaches Discord.
