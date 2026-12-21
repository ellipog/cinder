# Network

Network covers what Phoenix and Discord send each other: the gateway (the live connection that carries events) both ways, Phoenix's requests to Discord's HTTP API and their answers, requests a plugin makes as the signed-in user, and a cache of the account's servers, channels, members, friends and recent messages built from the gateway.

| Name | Kind | Status |
| --- | --- | --- |
| `gateway.receive`, `gateway.receive.<TYPE>` | points (filters) | Unit-tested on fake payloads. Not checked in Discord |
| `gateway.send` | point (filter) | Unit-tested. Not checked in Discord |
| `http.request` | point (filter) | Unit-tested on fake requests laid out as Phoenix's. Checked in Discord: plugins see Phoenix's requests, and a changed URL goes out |
| `http.response` | point (filter) | Unit-tested. Checked in Discord: a changed history body is what Phoenix shows |
| `state.ready`, `state.guild`, `state.channel`, `state.role`, `state.member`, `state.relationship`, `state.user`, `state.message`, `state.history` | points (events) | Unit-tested |
| `discord.request` | capability | Works against a local fake API. Not yet sent to the real one |
| `state.get`, `state.list`, `state.messages` | capabilities | Unit-tested |
| `messages.local_history` | point (local rows) | Host-tested |
| `saved.hide_authors` | capability | Unit-tested on stores laid out as Phoenix's. Checked in Discord |
| `media.image` | point (media's, run here) | Unit-tested. Not checked in Discord |

The hooks are found in Phoenix 2.0.101652 and come out of `cinder plan` as the `[net]` table and five `net_*` hooks. Hide Blocked Users (plugins/hide_blocked) ran in Discord on 2026-12-17: the receive, request and response hooks fire, and Phoenix showed the history it changed. The rest is under [Not checked in Discord](#not-checked-in-discord).

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `gateway.intercept` | Read, change or block the live events between Discord and your client, but not your login token | High |
| `http.intercept` | Read, change or cancel your client's requests to Discord and the answers, but not your login token | High |
| `discord.request` | Make requests to Discord as you, such as sending messages | High |
| `state.read` | See your servers, channels, members, roles and friends | Medium |
| `messages.read` | Read the messages your client receives, including edited and deleted ones | High |
| `messages.change` | Change or stop the messages you send before they go out | High |

| Point or capability | Needs |
| --- | --- |
| `gateway.receive`, `gateway.receive.<TYPE>`, `gateway.send` | `gateway.intercept` |
| `http.request`, `http.response` | `http.intercept` |
| `discord.request` | `discord.request` |
| `state.ready`, `state.guild`, `state.channel`, `state.role`, `state.member`, `state.relationship`, `state.user` | `state.read` |
| `state.message` | `messages.read` |
| `state.history` | `messages.read` |
| `state.history_attachment` | `messages.read` |
| `messages.local_history` | `messages.read` and `ui.mount` |
| `state.get`, `state.list` | `state.read` |
| `state.messages` | `messages.read` |
| `saved.hide_authors` | `gateway.intercept` |
| `messages.outgoing` | `messages.change` |
| `media.image` | `media.display` (see [media.md](media.md)) |

## The login token

No plugin ever gets the token, in any payload or answer:

- `gateway.send` shows the identify and resume messages with `"token":"<token>"` in place of the token. Cinder puts the real one back in `d.token` before Phoenix sends it, copied from Phoenix's own string, so Cinder's Calx code never holds it. A plugin's answer must keep `"d":{"token":"<token>",...}` exactly once, or the message goes out as Phoenix made it.
- `http.request` never shows `Authorization`, `Cookie`, `Set-Cookie`, `X-Fingerprint` or any header whose name contains `auth`, `token`, `secret`, `password`, `captcha` or `session`, nor any header Phoenix marks sensitive. Headers are read-only.
- `discord.request` reads the token from Phoenix's first request to Discord's API, straight from Phoenix's memory into native/net_core.c, and adds it to the plugin's request after the `http.request` filter has seen it.

## Other tokens and account data

Other credentials are held back or masked the same way, with one list for `discord.request` and the filters (`secret_path` in native/net_request.calx):

- **Held back.** Requests and answers for these paths never reach `http.request` or `http.response`, and `discord.request` refuses them: anything with `/auth`, `/oauth2`, `/mfa` or `remote-auth` in its path, and under `/users/@me/`: `delete`, `disable`, `email`, `phone`, `password`, `harvest`, `billing`, `sessions`, `devices`, `connections` (with each connected account's `access-token`) and `settings-proto`. Request bodies with a `password`, `new_password` or any key ending in `token`, and an MFA `code` with its `ticket`, never reach `http.request`. Paths are compared as a server reads them: percent escapes decoded, any case, extra or trailing slashes dropped.
- **Masked.** In what `gateway.receive`, `gateway.receive.<TYPE>` and `http.response` show, and in `discord.request`'s answers, every JSON key ending in `token` (in any case: `token`, `access_token`, `analytics_token` and so on) reads `"<token>"`, unless it's `null`. That covers `VOICE_SERVER_UPDATE` and `STREAM_SERVER_UPDATE`, whose `d.token` lets a client into a voice call or a stream.
- **Phoenix gets the real values.** When a plugin returns a masked payload unchanged, or drops it, Phoenix reads what Discord sent. When it changes one, each `"<token>"` under a key ending in `token` is put back from the same place in the original. The change is ignored, and Phoenix reads the original, when a `"<token>"` has no token at its place, or a text, number, boolean or `null` beside a token was changed, added or removed: a plugin can't point a voice server's `endpoint`, or READY's `resume_gateway_url`, somewhere else. Lists and objects beside a token can change (READY's `guilds`, say).
- A response body that looks like it holds a key ending in `token` but isn't JSON never reaches `http.response`.

## Points

Each filter runs on the Phoenix thread doing the work, and Phoenix waits for it: up to 50 ms for each subscribed plugin (`bus.FILTER_MS`). A filter that runs past that is skipped and the payload goes on unchanged, so a slow or stuck plugin can't block Discord, but it does slow it. Subscribe to the narrowest point you need: `gateway.receive.MESSAGE_CREATE` runs only for new messages, `gateway.receive` for every gateway message.

### `gateway.receive`

A filter for every message Discord's gateway sends Phoenix, after decompression, before Phoenix parses it. The payload is the message's JSON text as it came:

```json
{"t":"MESSAGE_CREATE","s":42,"op":0,"d":{"id":"1100000000000000002","channel_id":"1100000000000000001","content":"hello","author":{"id":"1100000000000000009"}}}
```

- Only dispatches (`op` 0) can change. Answers for heartbeat acks, hellos, reconnects and other ops are ignored.
- Return it with a different `t` or `d` to change what Phoenix reads. `s` and `op` always stay as they came, so Phoenix's resume keeps working.
- Drop it and Phoenix reads `{"t":"CINDER_DROPPED","s":S,"op":0,"d":{}}`, an event type it doesn't know, with the same sequence number. Phoenix never sees the original.
- Answers that aren't JSON, or lack a text `t` or a `d`, are ignored.
- Keys ending in `token` read `"<token>"` (see [Other tokens and account data](#other-tokens-and-account-data)).

### `gateway.receive.<TYPE>`

The same filter for one dispatch type, such as `gateway.receive.MESSAGE_DELETE`, with the same payload and rules. It runs after `gateway.receive`, on what that filter gave. Cinder finds the type in the first 64 bytes of the message (or its last 128), without parsing it, so a message no plugin wants costs one short search.

### `gateway.send`

A filter for every message Phoenix sends the gateway, before it's sent:

```json
{"op":3,"d":{"status":"online","since":0,"activities":[],"afk":false}}
```

- Return it changed to send that instead. Drop it to send a heartbeat (`{"op":1,"d":null}`) in its place, which changes nothing on Discord's side.
- Heartbeats, identify and resume (ops 1, 2 and 6) can't be dropped and can't become another op. Answers that try are ignored.
- Identify and resume carry `"token":"<token>"` (see [The login token](#the-login-token)).
- At most 1 MB.

### `http.request`

A filter for Phoenix's HTTP requests, at their first poll, before they're sent:

```json
{
  "method": "POST",
  "url": "https://discord.com/api/v9/channels/1100000000000000001/messages",
  "headers": { "content-type": "application/json", "user-agent": "...", "x-discord-locale": "en-US", "content-length": "43" },
  "body": "{\"content\":\"hello\",\"nonce\":\"1\",\"tts\":false}",
  "body_size": 43
}
```

- `body` is the body as text when Phoenix gave it as one UTF-8 block of at most 1 MB, else `null`. `body_size` is its length in bytes, 0 for none, or -1 for a body Cinder can't read.
- Return `null` (drop it) to cancel the request: Phoenix sends it to a closed local port instead, so it fails at once and nothing leaves.
- Return it with a different `body` to send that. A `Content-Length` header is set to the new length. Only a body that was shown as text can change.
- Return it with a different `url` to send it there. The new address must be `https` with no user name, on the same host or one of Discord's (`discord.com`, `discordapp.com`, `discordapp.net`, `discord.media` and their subdomains). It can't be a held-back path, or change `/users/@me`, since the request keeps the session's token. Others are ignored.
- `method` and `headers` are read-only.
- `discord.request` calls run through this filter too, before they leave. There a drop cancels the call; changes are ignored.

### `http.response`

A filter for the answers to Phoenix's requests, once the whole body has arrived and before Phoenix reads it:

```json
{
  "url": "https://discord.com/api/v9/channels/1100000000000000001/messages?limit=50",
  "method": "GET",
  "status": 200,
  "body": "[{\"id\":\"1100000000000000002\",\"content\":\"hei verden\"}]"
}
```

- Return it with a different `body` to give Phoenix that. `url`, `method` and `status` are read-only. A drop keeps the answer.
- Only bodies of at most 8 MB that are UTF-8 text. Answers from Discord's media hosts aren't shown.
- `method` is `OTHER` when Cinder didn't see the request go out. A request whose URL a plugin changed at `http.request` keeps its method.
- Keys ending in `token` in the body read `"<token>"`, and account paths aren't shown (see [Other tokens and account data](#other-tokens-and-account-data)).

### `messages.outgoing`

A filter for each message you send, before it goes out. Unlike the other points, Phoenix doesn't wait on the filter: Cinder holds the request at its first poll and asks the plugins on a thread of its own, so each plugin has up to 10 seconds, for example to translate the text with `network.fetch`. Phoenix shows the message as sending meanwhile. When the answer is in, Phoenix polls again and the request goes on with the same nonce, so Discord's echo replaces the local copy and no failed duplicate is left.

```json
{
  "channel_id": "1100000000000000001",
  "content": "hei verden",
  "message": { "content": "hei verden", "nonce": "1", "tts": false, "flags": 0 }
}
```

- Return it with a different `content` to send that text. Only `content` changes; the rest of `message` (nonce, reply, stickers) goes as Phoenix made it.
- Return `null` (drop it) to stop the message. Phoenix shows it as failed to send, with Discord's retry and delete.
- A plugin that fails or takes over 10 seconds stops the message too, so nothing goes out that a plugin was meant to change. The 10 seconds include waiting for the plugin's earlier messages. A plugin that's skipped elsewhere for being slow is still asked here.
- An empty `content` or an answer that isn't JSON sends the message as Phoenix made it.
- Only `POST /api/v<n>/channels/<id>/messages` to Discord with a JSON body of at most 64 KB and a non-empty `content`. Messages with files (multipart bodies) go out unchanged.
- After a plugin changes the text, Phoenix's local copy shows the original until Discord's echo replaces it.

[plugins/translator](../../plugins/translator) translates what you send this way.

### `messages.local_history`

For a loaded message page, the plugin gets `{ "channel_id", "after", "before" }` with exclusive message ID bounds. Return an array of `{ "id", "channel_id", "author" }` for locally saved deletions. The author needs an `id` and `username`. Draw the saved content at `ui.message_body` for that ID. The default body is `(deleted)`.

Cinder merges up to 100 missing rows in send order, using the current author profile when available. Live rows win. The layout index uses the message, channel and author IDs for grouping and bubble placement. Local rows do not enter Cinder's message cache, `state.history` or the gateway.

If a response filter shortens a page, the oldest visible live ID remains the lower bound. An older saved deletion must not become the cursor for the next page and skip messages Discord has not shown yet.

### `state.*`

Events from the state cache, after it applies a dispatch. The cache runs only while a plugin subscribes to a `state.*` point, calls a `state.*` capability, or is enabled with `state.read` or `messages.read` in its manifest. Once on, it stays on until Discord restarts, since it can't catch up on what it missed.

| Point | Payload |
| --- | --- |
| `state.ready` | `{ "complete", "user", "guilds", "channels", "relationships" }` once READY is applied: the counts of each and the account's user |
| `state.guild` | `{ "op": "create" \| "update" \| "delete", "guild" }` |
| `state.channel` | `{ "op", "channel" }`, threads too |
| `state.role` | `{ "op", "role" }` with `guild_id` in the role |
| `state.member` | `{ "op", "member" }` with `guild_id` in the member |
| `state.relationship` | `{ "op", "relationship" }` |
| `state.user` | `{ "user" }` when the account's user changes |
| `state.message` | `{ "op", "channel_id", "id", "before", "after" }` |
| `state.history` | `{ "channel_id", "ids", "latest" }` for a nonempty message page. `latest` is false for `before`, `after` and `around` requests. |
| `state.history_attachment` | One original message object per row with attachments on a history page, even outside the 100-message cache. Pages can overlap. This excludes locally restored rows and contains no file bytes. |

`state.message` is what a message logger needs. `op` is `create`, `update` or `delete`; a bulk delete gives one `delete` for each message. `before` is the message as the cache had it, or `null`. `after` is the message after the change: for an update, the old message with the update's fields on top, so it's whole even when Discord sends only some fields; `null` for a delete.

`complete` is `true` when the cache has applied READY since it started, so it has everything the gateway sent; `false` when it started after READY, or fell behind and skipped dispatches, and fills in as they come.

A cache that starts after READY gets the account's relationships from Discord: once the session is known, Cinder asks for `/users/@me/relationships` through `discord.request` and adds each relationship the cache lacks, with a `state.relationship` `add` for it. So a plugin turned on while Discord is open knows who's a friend and who's blocked without a restart. Nothing else is fetched; guilds, channels and members fill in as the gateway sends them.

## Capabilities

Each takes one JSON object and gives one back. Errors are one line.

### `discord.request`

A request to Discord's HTTP API as the signed-in user, with Phoenix's session:

```json
{ "method": "POST", "path": "/channels/1100000000000000001/messages", "json": { "content": "hello" } }
{ "method": "GET", "path": "/users/@me/relationships" }
{ "method": "GET", "path": "/channels/1100000000000000001/messages", "query": { "limit": 10, "before": "1100000000000000005" } }
```

```json
{ "status": 200, "headers": { "content-type": "application/json", "x-ratelimit-remaining": "4" }, "json": { "id": "1100000000000000004" } }
```

- `method` is `GET` (the default), `POST`, `PUT`, `PATCH` or `DELETE`. `path` starts with `/`, without the query; `query` is an object of text, whole numbers and booleans.
- `json` sends a JSON body with `Content-Type: application/json`. `body_base64` sends bytes as given.
- `headers` takes only `Content-Type` and `X-Audit-Log-Reason`. Cinder adds the token and the headers Phoenix sends with its own requests (user agent, `X-Super-Properties`, locale, time zone, language, origin and referer).
- The answer has `status`, the `content-type`, `retry-after` and `x-ratelimit-*` headers, and `json` for a JSON body (with every key ending in `token` reading `"<token>"`), else `body_base64`. Any status is an answer; follow `retry-after` on 429.
- Refused: the held-back paths in [Other tokens and account data](#other-tokens-and-account-data), changing `/users/@me`, and a `GET` with a body.
- Redirects aren't followed: a 3xx answer comes back as it is.
- At most 50 calls in 10 seconds across all plugins, 15 seconds each, answers up to 16 MB.
- Fails with `Discord's session isn't known yet` until Phoenix has made its first API request, and `cancelled by a plugin` when an `http.request` filter drops it.
- It goes out through Cinder's HTTP client (std.http), not Phoenix's. Discord sees the same token and headers, but not Phoenix's connection or TLS fingerprint.

### `state.get`

```json
{ "kind": "channel", "id": "1100000000000000001" }
{ "kind": "member", "guild_id": "1100000000000000007", "id": "1100000000000000009" }
```

```json
{ "complete": true, "value": { "id": "1100000000000000001", "type": 1, "recipients": [...] } }
```

`kind` is `user` (`id` optional, the account's user without it), `guild`, `channel`, `role`, `member` or `relationship`. `role` and `member` need `guild_id`. `value` is the object as Discord last sent it, or `null`.

The account's own user holds what others see of it: `id`, `username`, `global_name`, `discriminator`, `avatar`, `avatar_decoration_data`, `banner`, `banner_color`, `accent_color`, `bio`, `bot`, `public_flags`, `primary_guild` and `clan`. Its email, phone and sign-in details are left out, in `state.ready` and `state.user` too.

### `state.list`

```json
{ "kind": "channels", "guild_id": "1100000000000000007" }
{ "kind": "channels" }
```

```json
{ "complete": true, "items": [ ... ] }
```

`kind` is `guilds`, `channels`, `members`, `roles` or `relationships`. `channels` without `guild_id` gives the DMs and group DMs. `members` and `roles` need `guild_id`. Members are only those Discord has sent this client.

### `state.messages`

```json
{ "channel_id": "1100000000000000001", "limit": 20 }
{ "channel_id": "1100000000000000001", "id": "1100000000000000002" }
{ "id": "1100000000000000002" }
{ "channel_id": "1100000000000000001", "id": "1100000000000000002", "fetch": true }
```

```json
{ "complete": true, "items": [ { "id": "...", "content": "..." } ] }
{ "complete": true, "value": { "id": "1100000000000000002", "content": "hello" } }
```

The messages the cache holds for a channel, oldest first: what the gateway sent while the cache ran, and history Phoenix loaded (after any `http.response` filter). With `id`, that message or `null`, and with `id` but no `channel_id`, the message with that id in any channel the cache holds. `limit` is 1 to 100, 50 by default. A delete removes the message, and its `state.message` event carries it as `before`. When a `gateway.receive.MESSAGE_DELETE` filter drops the delete, the cache keeps the message, as Phoenix does.

The cache can lack messages that are on screen, when Phoenix showed them without loading their history while the cache ran. With `fetch: true`, an `id` and a `channel_id`, a message the cache lacks is asked of Discord: one `GET /channels/{id}/messages?around={id}&limit=1` as you, counted in `discord.request`'s limit, and kept like loaded history. It takes a request's time, so call it with `start_call`. The plugin needs only `messages.read`. A failed request fails the call with what Discord answered.

### `saved.hide_authors`

```json
{ "authors": ["1100000000000000030", "1100000000000000040"] }
```

```json
{ "authors": 2 }
```

Phoenix saves the messages it shows in its store (`store/<account>/cache.sqlite` in its data folder) and draws a channel from there when it opens, before anything comes over the network, so the filters above never see those messages. This names the authors whose saved messages Cinder removes, replacing the plugin's earlier list. Cinder removes them each time Discord starts, before Phoenix opens its store, from every account's store. Messages already on screen stay until then.

When an author is no longer named, by any enabled plugin, Cinder clears every saved message and every channel's place in its history at the next start, as Phoenix does when its own cache format changes, and Phoenix loads each channel from Discord again. That's how messages a plugin kept out come back: Phoenix never saved them. Turning the plugin off does the same. A store Cinder can't read or change is left as it is and tried again at the next start, with a line in Cinder's log.

The list is kept in `saved-messages/authors/<plugin>.json` in Cinder's folder, and only lists of enabled plugins with `gateway.intercept` count. With none, Cinder doesn't open the store.

## Examples

These are the three cases the area was built to make possible. Each is a unit test in native/net.calx running the real hook code on fake Phoenix structures, with a plugin on its own thread answering through the bus.

**Translating history** (`translated_history`). A plugin with `http.intercept` subscribes to `http.response`, and for `GET .../channels/{id}/messages` answers with the body's `content` fields translated. Phoenix shows the translated history, and `state.messages` holds the translated text too.

**A message logger** (`message_logger`). A plugin with `gateway.intercept` and `messages.read` subscribes to `state.message` and `gateway.receive.MESSAGE_DELETE`. It gets every edit with `before` and `after`. For a delete it reads the message with `state.messages` and drops the delete, so Phoenix keeps showing the message; the logger can then mark it with its own UI. [plugins/message_logger](../../plugins/message_logger) is the full plugin.

**Outgoing text** (`outgoing_text_changed_and_cancelled`). A plugin with `http.intercept` subscribes to `http.request`, rewrites `content` in a `POST .../messages` body (the length header follows), and cancels another message by dropping it, so it never leaves.

## Cost

Measured with `CINDER_NET_BENCH=/path/file calx test --release -L build native/net.calx costs`, on the gateway receive hook with a 1 KB dispatch:

| Case | Per message |
| --- | --- |
| No plugin wants anything | 2 ns |
| A plugin subscribes to another dispatch type | 98 ns |
| One plugin filters every message and keeps it | about 4 µs, mostly the hand-off to the plugin's thread and back |

When no plugin wants anything, each network hook does one atomic load and returns; that's the first row. The one exception is the request hook before Phoenix's first API request, which Cinder reads once for the session. Otherwise a hook looks at a request or answer only when a point that needs it has a subscriber, or the cache is on. `CINDER_NET_MEASURE=/path/file` writes each hook's calls and average time to that file every 30 seconds inside Discord.

## Limits

- Gateway messages up to 64 MB are filtered; larger ones go through untouched. Sent messages up to 1 MB.
- Request bodies are shown up to 1 MB, response bodies up to 8 MB, URLs up to 2 KB.
- The cache keeps 100 messages for each of the 100 most recent channels, and up to 50,000 members and 50,000 users.

## Testing

`make test-network` checks formatting and runs the unit tests of native/net_state.calx, native/net_request.calx, native/net_outgoing.calx and native/net.calx. `held_messages` holds a sent message on a fake task waker, has a plugin translate it, and checks the next poll sends the new text with its length, that a drop cancels it, and that no hold or waker is left. The hook tests build Phoenix's structures (request futures with their header map, `Bytes` bodies, body readers, gateway payloads) in memory from a counting allocator and check that nothing leaks. `discord_request_uses_the_session` sends to a local server and checks the token and headers it receives, the token removed from the answer, and a plugin cancelling the call. `credentials_masked_for_plugins` runs a `VOICE_SERVER_UPDATE`, a READY with `analytics_token`, an `access_token` answer and a billing answer through the hooks.

`make test-saved` runs native/saved.calx's tests on stores laid out as Phoenix's (`messages` keyed `<channel>:<message>`, windows in `meta`): authors removed, a second author added, an author no longer named clearing the store, a plugin turned off, and a store without Phoenix's tables left alone and retried. `make test-hide-blocked` runs it end to end, from the plugin naming who's blocked to the sweep at the next start.

`CINDER_DISCORD_API` points `discord.request` at a fake Discord, such as `http://127.0.0.1:8080/api/v9`. It's used only when it's `http://127.0.0.1` or `http://localhost` (any port), since the request carries the token; anything else is ignored, with one line in Cinder's log. Media's uploads also go to this machine only while it's set that way (see [media.md](media.md)).

## Not checked in Discord

The harness was paused before any live run, so these are still to check in a test instance:

- That the gateway send hook fires (receive, request and response do), and the gateway payload variant and the order of `"t"` in Discord's messages.
- That Phoenix ignores `CINDER_DROPPED`, and reads a swapped gateway payload correctly.
- That the token and session headers are captured from Phoenix's first API request.
- Translation on a real DM's history, with a screenshot.
- A synthetic MESSAGE_UPDATE and MESSAGE_DELETE through Phoenix's own parsing.
- Cancelling a real request, and a changed body's length.
- Holding a sent message for `messages.outgoing`, and Discord's echo replacing Phoenix's local copy.
- Whether Phoenix's image downloads go through the request hook (for `media.image`).
- The overhead numbers inside Discord.
