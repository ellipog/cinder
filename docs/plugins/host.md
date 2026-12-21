# Plugin host

The plugin host runs WebAssembly plugins inside Discord. Each enabled ABI 3 plugin is one long-lived Wasmtime instance with a worker thread of its own, started with Discord. It reaches Discord through the bus: it subscribes to points, filters and adds to what Discord shows, and calls capabilities by name with JSON. The host also gives it storage, a files folder, timers, a log, settings and `network.fetch`.

The host is native/host.calx, the bus native/bus.calx, the permission catalog native/host_perms.calx, and the Wasmtime side wasmtime_bridge.c. Plugins written in Calx use [sdk.calx](../../sdk.calx). Any language that builds to WebAssembly can use the raw ABI below.

## Files

| Path | Holds |
| --- | --- |
| `~/.config/cinder/plugins/<Name>.toml` | The manifest |
| `~/.config/cinder/plugins/<Name>.wasm` | The module, at most 16 MiB |
| `~/.config/cinder/native.toml`, `[plugins]` | Which plugins are on |
| `~/.config/cinder/data/<Name>/settings.json` | Its settings' values |
| `~/.config/cinder/data/<Name>/storage.json` | Its storage |
| `~/.config/cinder/data/<Name>/files/` | Its files folder |
| `~/.cache/cinder/plugins/<Name>.log` | Its log, moved to `.log.1` past 1 MiB |

`CINDER_CONFIG` replaces `~/.config/cinder`. The file's name must be the manifest's `name`.

## Life of a plugin

1. Discord starts. Every area registers its points and capabilities, then the host starts.
2. The host reads each manifest with `abi = 3` and `trust = "wasm"` that's switched on, compiles the module, and instantiates it with the manifest's memory limit.
3. It calls `cinder_init`, which subscribes to points and starts timers. It has 10 seconds.
4. The plugin's thread then waits for jobs: events, filters, mount points, UI events, capability calls and timers. They run one at a time, in order. A timer that's due runs after a job that waits, and one timer runs between two jobs.

A plugin gets only the jobs for points it subscribed to. A point nobody subscribes to costs a hook one atomic load (`bus.wants`), and nothing is built or sent.

### Deadlines

| Job | Deadline |
| --- | --- |
| `cinder_init` | 10 s |
| Filter, mount point | 50 ms (`bus.FILTER_MS`), less when the point's [budget](#budget-per-point) is less |
| UI event | 2 s |
| Capability another plugin or Cinder calls | 10 s |
| Event, timer | 5 s |

The deadline counts the plugin's own code. An import call that takes 10 ms or more, such as `network.fetch`, gives its time back. A filter or mount point that runs past its deadline is skipped: its payload goes on unchanged, or it adds nothing.

A handler that's only late gets to finish: it's stopped once it has run for its deadline or 500 ms (`host.GRACE_MS`), whichever is longer. Stopping it part way leaves its memory half changed, so Cinder drops the instance and starts a new one, which runs `cinder_init` again. Storage, settings, files and subscriptions stay. What the plugin kept in memory, `state`, its timers and the calls it had started are gone.

While a `call` waits, the plugin's other jobs wait too, and its filters are skipped. A call that can take long, such as a request, can run apart instead: [Calls that don't wait](#calls-that-dont-wait).

### Budget per point

Each point also has a budget for all its plugins together, per payload, so slow plugins don't add up.

| Points | Budget |
| --- | --- |
| `keys.*`, `window.*`, `links.*`, `view.*`, `element.*`, `menu.*`: Discord's UI thread waits on them | 30 ms (`bus.UI_BUDGET_MS`) |
| The rest | 100 ms (`bus.BUDGET_MS`) |

An area sets another with `bus.budget(point, ms)`, 1 to 1,000 ms, for one point or a `prefix.*`. `gateway.receive` and `gateway.receive.TYPE` are two points, each with its own budget.

A filter asks its plugins one after the other, in load order. Each waits its own 50 ms or what's left of the budget, whichever is less. With less than 1 ms left, the plugins after are skipped and the payload goes on as it is. A plugin the budget cut short isn't stopped: it may finish within its own 50 ms, its answer is thrown away, and that isn't held against it.

A mount point asks all its plugins at once and waits for the slowest, at most 50 ms (30 ms on the UI thread's points), so order doesn't matter there.

### Skipped for a while

A plugin misses when it:
- uses its whole deadline at a filter or mount point without answering;
- used the most of a budget that ran out, so plugins after it were skipped.

After three misses in a row (`bus.BENCH_AFTER`) it's skipped at every filter and mount point for 1 s, then asked again. If it misses again, it's skipped for twice as long, up to 60 s. One answer in time brings it back, with no misses. A plugin whose thread has been busy with one job for 50 ms or more, such as a `call` that waits, is skipped without waiting for it.

Skipping goes by time used, not by place in the load order. When a budget runs out, the plugin that used the most of it misses, even if it answered within its own deadline. The plugins skipped or cut short after it don't, and neither do the others that answered. So a slow plugin early in the order doesn't keep pushing out the ones after it: after three misses it's skipped itself, and they get the budget.

Being skipped writes a line to the plugin's log and to Cinder's `native.log` (`~/.cache/cinder/native.log`, or `CINDER_LOG`), such as `plugin Translate: skipped at every point for 1 s: it took over its 50 ms at gateway.receive`. Skips for another plugin's time or a busy thread are written at most once a minute per plugin. A running plugin's card on the Plugins page says "Too slow: skipped for now" while it's skipped, and how many times it was since Discord started after that. `bus.health(plugin)` gives the numbers.

### Turned off

| What happened | Then |
| --- | --- |
| Stopped five times in five minutes for running too long | Turned off |
| A trap: a panic, `unreachable`, memory past the manifest's limit | Turned off at once |
| An import broke a rule: memory out of bounds, text that isn't UTF-8 | Turned off at once |
| `cinder_init` failed or gave non-zero | Not started |

A plugin that's turned off:
- gets a line in its log;
- causes the event `host.plugin_off` with `{ "plugin", "reason" }`;
- causes a toast in Discord, for example "Translate was turned off: it kept taking too long";
- is switched off in native.toml until the user turns it back on.

## Manifest

```toml
name = "Translate"
version = "1.2.0"
authors = ["Ada"]
description = "Translates messages"
abi = 3
permissions = ["network.fetch", "ui.mount"]
points = ["menu.message", "ui.message_accessory"]
hosts = ["api.example.com", "*.deepl.com"]
provides = ["Translate.text"]
memory = 32

[[settings]]
key = "target"
type = "select"
label = "Translate to"
options = ["en", { value = "nb", label = "Norsk" }]
default = "nb"
```

| Key | Required | Rules |
| --- | --- | --- |
| `name` | yes | 1 to 32 letters, digits, `_` and `-`, starting with a letter or digit. Not one of Cinder's own names, in any case: `cinder`, `plugins`, `host` and every area a point, capability or permission starts with (`RESERVED_NAMES` in manifest.calx), such as `settings`, `discord`, `files`, `media`, `ui`, `voice`, `gateway`, `http` or `state` |
| `title` | no | The name people see, such as `Media Codecs`: one line of up to 48 characters, without spaces at either end. Without it, `name` is shown |
| `version` | yes | Like `1.0.0`, starting with a digit |
| `authors` | yes | 1 to 10 names, each one line of up to 64 characters |
| `description` | no | One line, up to 300 characters |
| `abi` | yes | `3` |
| `trust` | no | `wasm` (default) or `native` ([native.md](native.md)) |
| `permissions` | no | Up to 32 permission names |
| `points` | no | Up to 64 points it may subscribe to. `<prefix>.*` covers every point under the prefix |
| `hosts` | with `network.fetch` | Up to 16 hosts `network.fetch` may reach: `api.example.com`, `*.example.com` (subdomains only) or `localhost` |
| `provides` | no | Up to 32 capabilities it offers other plugins, each `<Name>.<what>` |
| `settings` | no | Up to 64 `[[settings]]` tables, below |
| `build` | no | Only with `trust = "native"`: how the store builds its C code ([native.md](native.md#build-table)) |
| `memory` | no | The most linear memory in MiB, 1 to 512. Default 64 |
| `after` | no | Native plugins: up to 16 plugins it loads after |

Any other key, a duplicate setting or a broken rule makes the manifest invalid, and the plugin doesn't start. Cinder's log says why, and so does `host.plugins`.

### Settings

Cinder draws each plugin's settings page from its settings ([ui.md](ui.md)), saves changes and tells the plugin.

| Key | For | Rules |
| --- | --- | --- |
| `key` | all but `section` | 1 to 64 of `a-z`, `0-9` and `_`, starting with a letter |
| `type` | all | `switch`, `text`, `number`, `select`, `color`, `keybind`, `list` or `section` |
| `label` | all | 1 to 80 characters, one line |
| `description` | all | One line, up to 300 |
| `default` | all but `section` | A value of the type. Default below |
| `placeholder` | `text`, `list` | One line, up to 80 |
| `max_length` | `text` | 1 to 100,000 characters. Default 1,000 |
| `multiline` | `text` | Allows line breaks |
| `secret` | single-line `text` | Masks the field, including while editing, with Show and Hide in plugin settings. This is display masking, not encryption. The plugin still gets the stored value. |
| `min`, `max`, `step` | `number` | Values are kept within `min` and `max` |
| `options` | `select` | 1 to 100 options: a string, or `{ value, label }` |
| `multiple` | `select` | The value is a list of options |
| `max_items` | `list` | 1 to 1,000 items. Default 50 |

| Type | Value | Default |
| --- | --- | --- |
| `switch` | `true` or `false` | `false` |
| `text` | text | `""` |
| `number` | a number | `0` |
| `select` | an option's value, or a list with `multiple` | the first option, or `[]` |
| `color` | `#rrggbb` | `#5865f2` |
| `keybind` | text such as `ctrl+shift+t` | `""` |
| `list` | a list of text | `[]` |
| `section` | none: a heading for the settings after it | |

A plugin reads its values with `settings.get`. When someone changes one, the plugin gets the event `settings.changed` with `{ "key", "value" }`.

## Permissions

The catalog is native/host_perms.calx. Each permission has a name, one plain line people see before they turn a plugin on, and a risk: low, medium or high. Each area adds its rows there and documents them in its own doc. `plugins.<Name>` lets a plugin call the capabilities plugin `<Name>` provides.

The host checks:
- **Subscribing:** the point must be listed in `points`, someone must offer it, and the plugin needs the permission the offer names.
- **Capability calls:** the plugin needs the permission the capability's provider names. Its own storage, files, settings and log need none.
- **`network.fetch`:** the permission, plus a URL on one of the manifest's `hosts`.
- **Emitting:** only its own points, `<Name>.<what>`.

`native.code` describes what `trust = "native"` gives. Every native plugin has it, and a manifest can't list it.

`cinder --enable` and the Plugins page show a plugin's permissions before it goes on, and `cinder --list` gives them as JSON. What each shows and when it asks: [README.md](README.md#permissions).

For code that shows permissions:
- `host_perms.catalog()` and `host_perms.describe(name)` give the rows.
- `host_perms.asked(permissions, native, added)` gives what a plugin asks for: `native.code` first for a native one, then its manifest's permissions, an unknown one as high risk.
- `host_perms.text(p, hosts)` gives a row's line, with the hosts after `network.fetch`. `host_perms.said(p, hosts)` adds the name and risk, as `cinder --enable` shows it: "Connect to the websites its manifest lists: api.example.com (network.fetch, high risk)".
- `host_perms.line(name)` gives one permission's line, name and risk by name.
- The capabilities `host.permissions` and `host.plugins` give them as JSON.

The host's own permissions:

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `network.fetch` | Connect to the websites its manifest lists | high |
| `host.plugins` | See which plugins you have installed | low |

## ABI 3

A plugin is a WebAssembly module that exports `memory` and some of the handlers below, and imports from module `cinder`. Every handler returns `i32`. Text is UTF-8, passed as a pointer into the plugin's memory and a length in bytes.

### Exports

| Export | Arguments | Returns |
| --- | --- | --- |
| `cinder_init()` | | 0 when it started, anything else to refuse |
| `cinder_event(point_len, json_len)` | input 0 the point, 1 the JSON | ignored |
| `cinder_filter(point_len, json_len)` | input 0 the point, 1 the payload, or a mount point's context | 0 keep, 1 replace with what `reply` gave, 2 drop |
| `cinder_ui(handler_len, json_len)` | input 0 the handler, 1 the event ([ui.md](ui.md)) | 1 to answer with what `reply` gave, 0 for no answer |
| `cinder_capability(name_len, json_len, caller_len)` | input 0 the capability, 1 the JSON, 2 the calling plugin or `""` for Cinder | 1 done with `reply`'s JSON, 0 failed with `reply`'s text as the reason |

At a mount point, `cinder_filter` answers with 1 and a node or a list of nodes, or 0 for nothing. Timers fire `cinder_event` with the point `timer` and `{"id": N}`.

The arguments are the inputs' lengths. The plugin reserves that many bytes and calls `input` for each.

### Imports

All in module `cinder`. `i32` unless shown.

| # | Import | Does | Gives |
| --- | --- | --- | --- |
| 0 | `input(which, ptr)` | Copies the running handler's input `which` to `ptr` | its length, or -1 |
| 1 | `reply(ptr, len)` | Sets the handler's answer | 0 |
| 2 | `subscribe(ptr, len)` | Subscribes to a point | 0, or failed |
| 3 | `unsubscribe(ptr, len)` | | 0 |
| 4 | `emit(point_ptr, point_len, json_ptr, json_len)` | Sends an event at one of its own points | 0, or failed |
| 5 | `call(name_ptr, name_len, json_ptr, json_len) -> i64` | Calls a capability | the answer's length, or -1 - the reason's length |
| 6 | `result(ptr)` | Copies the last answer, value or reason to `ptr` | its length |
| 7 | `log(ptr, len, level)` | Adds a line to its log. Level 0 debug, 1 info, 2 warn, 3 error | 0 |
| 8 | `storage_get(key_ptr, key_len) -> i64` | Looks up a stored value | its length, or -1 |
| 9 | `storage_set(key_ptr, key_len, value_ptr, value_len)` | Stores a value | 0, or failed |
| 10 | `storage_delete(key_ptr, key_len)` | | 0, or 1 when it couldn't be saved |
| 11 | `timer(ms: i64, repeat) -> i64` | Starts a timer, every `ms` when `repeat` is 1 | its id, or -1 |
| 12 | `cancel(id: i64)` | Stops a timer | 0, or 1 when there's none |
| 13 | `now_ms() -> i64` | Unix time in milliseconds | |
| 14 | `random(ptr, len)` | Fills `ptr` with up to 65,536 random bytes | 0 or 1 |
| 15 | `state_get(slot) -> i64` | Reads one of 64 numbers kept between calls | |
| 16 | `state_set(slot, value: i64)` | | 0 or 1 |
| 17 | `provide(ptr, len)` | Offers a capability from `provides`. Fails when Cinder or another plugin provides that name already | 0, or failed |
| 18 | `monotonic_ns() -> i64` | A clock for measuring time | |

"Failed" is 1 + the reason's length, and `result` copies the reason out. After `call`, `storage_get` or a failure, call `result` with a buffer of the length it gave.

A plugin can't import anything else. One that does doesn't start.

## Capabilities

### For plugins

A plugin calls these with `call`. Each reaches only the calling plugin's own things.

| Capability | Takes | Gives |
| --- | --- | --- |
| `storage.get` | `{ "key" }` | `{ "value": text or null }` |
| `storage.set` | `{ "key", "value": text }` | `{}` |
| `storage.delete` | `{ "key" }` | `{}` |
| `storage.keys` | `{}` | `["key", ...]` |
| `files.read` | `{ "path", "base64"?: bool }` | `{ "data" }`: text, or base64 |
| `files.write` | `{ "path", "data", "base64"?: bool }` | `{}`. The file is written whole or not at all |
| `files.list` | `{ "path"?: folder }` | `["name", ...]` |
| `files.delete` | `{ "path" }`: a file, or an empty folder | `{}` |
| `settings.get` | `{ "key"? }` | that value, or every value by key |
| `settings.set` | `{ "key", "value" }` | `{ "key", "value" }` as saved |
| `settings.schema` | `{}` | its settings, as the manifest declares them |
| `log.write` | `{ "text", "level"?: "info" }` | `{}` |
| `network.fetch` | `{ "url", "method"?, "headers"?, "body"?, "timeout_ms"? }` | `{ "status", "headers", "body" }`, or `"body_base64"` for a body that isn't UTF-8 |
| `host.start` | `{ "name", "args"?: {} }` | `{ "id" }` at once. The answer comes later as the event `host.done` |
| `host.cancel` | `{ "id" }` | `{ "cancelled": bool }`, false when no such call is running |

Storage keys are 1 to 256 bytes, and a plugin's keys and values together are at most 8 MiB. File paths are names of letters, digits, `.`, `_` and `-` joined by `/`, inside the plugin's files folder. A file is at most 16 MiB.

`network.fetch` needs the permission and a URL on one of the manifest's `hosts`:
- methods: GET, POST, PUT, PATCH, DELETE or HEAD, and no body with GET or HEAD;
- no spaces or control characters in the URL;
- no redirects;
- header names of letters, digits and ``!#$%&'*+-.^_`|~``, and values without line breaks or NUL;
- no `Host`, `Cookie`, `Content-Length`, `Transfer-Encoding` or `Connection` headers, and `Set-Cookie` is left out of the answer;
- a timeout of 100 ms to 60 s (30 s default);
- answers of up to 8 MiB;
- only public addresses, except for `localhost` and `127.0.0.1` when the manifest lists them.

Everything else a plugin calls goes through the bus to the area that provides it: [ui.md](ui.md), [media.md](media.md), [video.md](video.md) and the other areas' docs.

### Calls that don't wait

`host.start` runs a capability on a thread of its own and gives the call's id at once. The plugin goes on handling its jobs, and its filters keep running. When the call ends, the plugin gets the event `host.done`:

```json
{ "id": 1, "name": "network.fetch", "value": { "status": 200, "headers": {}, "body": "..." } }
```

or, when the call failed, `{ "id", "name", "error" }`. Only that plugin gets it, without subscribing.

- `host.start` checks the call as `call` would: the permission, and for `network.fetch` the URL, method and headers. A call that fails a check fails at `host.start`, and no `host.done` comes.
- Storage, files, settings and the log answer at once, so `host.start` refuses them. Use `call`.
- What the call filters, such as `discord.request`'s `http.request`, skips the plugin's own filters, as it does for `call`.
- A plugin has at most 16 calls running at once. A cancelled call counts until it ends.
- `host.cancel` drops the call's answer, and no `host.done` comes. A request already sent runs until it's answered or times out.
- When the plugin stops, the answers of its running calls are dropped. Ids start at 1 again when it starts.

`host.start` and `host.cancel` are capabilities called with `call`, not imports, so ABI 3 doesn't change.

With the SDK, in a plugin with "Look up" in the message menu:

```calx
import sdk.{event, fetched, info, set_state, start_fetch, state, toast, ui_event, warn}

/// The state slot holding the running request's id + 1, or 0.
const ASKED: i32 = 0

@export_c("cinder_ui")
fn on_ui(handler_len: i32, json_len: i32) -> i32 {
    let e = ui_event(handler_len, json_len)
    if e.handler == "look_up" and state(ASKED) == 0 {
        match start_fetch("GET", "https://api.example.com/status", [], String()) {
            ok(id) => set_state(ASKED, id + 1),
            err(why) => warn(why),
        }
    }
    return 0
}

@export_c("cinder_event")
fn on_event(point_len: i32, json_len: i32) -> i32 {
    let e = event(point_len, json_len)
    let f = e.finished() else return 0
    if f.id + 1 != state(ASKED) {
        return 0
    }
    set_state(ASKED, 0)
    match fetched(f) {
        ok(r) => {
            if let err(why) = toast("{r.status}: {r.body}", "info") {
                info(why)
            }
        },
        err(why) => warn(why),
    }
    return 0
}
```

`start_call(name, args)` starts any other capability, and `cancel_call(id)` cancels. [examples/plugins/translate](../../examples/plugins/translate) runs every request this way.

### For Cinder

The Plugins page and the settings page call these.

| Capability | Permission | Takes | Gives |
| --- | --- | --- | --- |
| `settings.schema` | Cinder only | `{ "plugin" }` | the plugin's settings |
| `settings.get` | Cinder only | `{ "plugin", "key"? }` | a value, or every value by key |
| `settings.set` | Cinder only | `{ "plugin", "key", "value" }` | `{ "key", "value" }`, and the plugin gets `settings.changed` |
| `host.plugins` | `host.plugins` | `{}` | each ABI 3 plugin installed: name, on, running, version, description, authors, trust, permissions (with description and risk), hosts, whether it has settings, or why its manifest is invalid |
| `host.permissions` | none | `{}` | the catalog: `[{ "name", "description", "risk" }]` |

A plugin that calls `settings.*` reaches its own settings, never another plugin's.

### Points

| Point | Permission | Payload |
| --- | --- | --- |
| `host.plugin_off` | `host.plugins` | `{ "plugin", "reason" }` when the host turns a plugin off |
| `host.done` | none, sent only to the plugin | `{ "id", "name", "value" }` or `{ "id", "name", "error" }` when a call `host.start` started ends |
| `settings.changed` | none, sent only to the plugin | `{ "key", "value" }` |
| `timer` | none, sent only to the plugin | `{ "id" }` |

## Writing a plugin in Calx

[sdk.calx](../../sdk.calx) wraps every import and builds UI trees. A plugin that adds "Save image" to the image menu:

```calx
import std.json.{Json}
import sdk.{KEEP, call_json, contribute_all, event, menu_item, object, subscribe, text_of, ui_event, warn}

@export_c("cinder_init")
fn init() -> i32 {
    if let err(why) = subscribe("menu.image") {
        warn(why)
        return 1
    }
    return 0
}

@export_c("cinder_filter")
fn on_filter(point_len: i32, json_len: i32) -> i32 {
    let e = event(point_len, json_len)
    if e.name == "menu.image" {
        return contribute_all([menu_item("Save image", "save")])
    }
    return KEEP
}

@export_c("cinder_ui")
fn on_ui(handler_len: i32, json_len: i32) -> i32 {
    let e = ui_event(handler_len, json_len)
    if e.handler == "save" {
        if let err(why) = call_json("files.save", object([("url", Json.Str(text_of(e.context, "url")))])) {
            warn(why)
        }
    }
    return 0
}
```

```sh
calx build --target wasm32 -o build/save_image.wasm save_image.calx
```

| SDK | Does |
| --- | --- |
| `event`, `ui_event`, `request`, `input` | Read a handler's inputs |
| `replace`, `contribute`, `contribute_all`, `render`, `answer_ui`, `done`, `refuse`, `answer` | Answer, and give what the handler returns |
| `KEEP`, `REPLACE`, `DROP` | What `cinder_filter` returns |
| `subscribe`, `unsubscribe`, `emit`, `provide` | Points and capabilities |
| `call`, `call_json` | Call any capability |
| `start_call`, `cancel_call`, `Event.finished()`, `Finished` | Calls that don't wait |
| `storage_get`, `storage_set`, `storage_delete`, `storage_keys` | Storage |
| `file_read`, `file_read_bytes`, `file_write`, `file_write_bytes`, `file_list`, `file_delete` | Files |
| `settings`, `setting`, `set_setting` | Settings |
| `fetch`, `fetch_with` | `network.fetch` |
| `start_fetch`, `fetched` | `network.fetch` without waiting |
| `after`, `every`, `cancel`, `Event.timer()` | Timers |
| `log`, `debug`, `info`, `warn`, `error` | The log |
| `now_ms`, `monotonic_ns`, `random`, `state`, `set_state` | Time, randomness and numbers kept between calls |
| `node`, `row`, `column`, `text`, `button`, `menu_item`, ... and setters such as `.gap`, `.on_click` | UI trees ([ui.md](ui.md)) |
| `toast`, `update` | `ui.toast`, `ui.update` |

Calx has no globals. A plugin keeps small numbers in `state` slots and the rest in storage.

[examples/plugins/host_demo](../../examples/plugins/host_demo) uses most of it, and [tests/host_e2e.calx](../../tests/host_e2e.calx) runs it in the host.

## Testing

`make test-host` runs the bus's, the catalog's and the host's unit tests, then starts host_demo in the host in an empty config folder. The bus's tests run fake plugins that take set times: several slow ones on one point stay within its budget, the ones skipped hear why, and a plugin that answers in time again comes back. The host test subscribes, filters, calls capabilities both ways, answers a mount point and a UI event, fires a timer, changes a setting, and checks that a plugin that hangs is skipped for a while, then turned off, and one that traps is turned off.

[tests/host_async_e2e.calx](../../tests/host_async_e2e.calx) then runs host_demo's calls that don't wait against a fake server on 127.0.0.1: the answer as an event while a filter still answers, the checks, a timeout, cancel, 16 at once and a 17th refused, and the plugin stopped mid-request.

For a plugin of your own, [devtools.md](devtools.md)'s dev mode runs it in Discord from its folder and rebuilds it when files change. A dev plugin:
- starts without being installed or switched on;
- logs to `log` in its folder;
- has every job and capability call written to `trace`.

## Limits

| | |
| --- | --- |
| Module | 16 MiB |
| Memory | `memory` in the manifest, 64 MiB by default, at most 512 |
| Text in one import | 4 MiB. More fails the call with a reason, and an answer over it is ignored. Keep bigger files in the files folder and pass their names |
| Storage | 8 MiB |
| One file | 16 MiB |
| A `network.fetch` answer | 8 MiB |
| Calls running with `host.start` | 16 per plugin, cancelled ones counted until they end |
| Timers | 64, the shortest repeat 10 ms |
| Jobs waiting for one plugin | 1,000. Events past that are dropped |
| Plugins running | 256 |

## ABI 1 and 2

ABI 1 (accent colors) and ABI 2 (menu items) plugins run as before, in Cinder's runner, a fresh instance per call. Their manifests and imports don't change: [abi-1-2.md](abi-1-2.md).
