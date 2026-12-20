# Views

A plugin can change any part of Discord's interface: a view, which is one of Phoenix's GPUI `Render` types such as `ChatPaneView`, or an element, which is a div with a string id such as `add-friend-send`. It can replace it with its own UI, add UI before, after or inside it, hide it, or change its props.

| Name | Kind | Status |
| --- | --- | --- |
| `view.<name>/<place>` | points | Built, checked in-process. Not yet checked in Discord |
| `element.<id>/<place>` | points | Built, checked in-process. Not yet checked in Discord |
| `views.list` | capability | Built |
| `views.refresh` | capability | Built |

## Points

A point names what it changes and how:

```
view.<name>/<place>
element.<id>/<place>
```

- `<name>` is a view's type name, either its last part (`GoLivePicker`) or its full Rust path (`discord_desktop_voice::voice::go_live::GoLivePicker`). Generic arguments are left out of the short name.
- `<id>` is an element's id exactly as Discord sets it. Ids may hold `.`, `:` and `/`: the place is whatever follows the last `/`. Ids that start with `cinder-` are Cinder's own controls and aren't points.
- Each subscription is one change. A plugin that hides one thing and adds to another lists two points.

| Place | On a view | On an element | The plugin answers |
| --- | --- | --- | --- |
| `replace` | The plugin's UI instead of the view | The plugin's UI instead of the element's children | A UI tree |
| `before` | The plugin's UI above the view | The plugin's UI as the element's first child | A UI tree |
| `after` | The plugin's UI below the view | The plugin's UI as the element's last child | A UI tree |
| `inside` | The plugin's UI as the last child of the view's root div | The same as `after` | A UI tree |
| `back` | The plugin's UI behind the children of the view's root div, covering it | The plugin's UI behind the element's children, covering it | A UI tree |
| `hide` | Nothing drawn | The element isn't drawn and takes no space | Nothing, it isn't asked |
| `props` | Discord's own, with the props changed on the view's root div | Discord's own, with the props changed | Props |

To wrap a view, subscribe to both its `before` and `after` points.

To find names and ids:
- `views.list` gives every view and render closure Cinder can hook in this build.
- The devtools inspector (`devtools.frame`, [devtools.md](devtools.md#inspector)) lists what's on screen, with names, ids and where each is.
- `make atlas` writes the views and element ids in the build, with the source file that sets each, to `docs/plugins/atlas/views.md` on your machine. Search it with `rg -n 'GoLive' docs/plugins/atlas/views.md`.

## What a plugin answers

The draw places (`replace`, `before`, `after`, `inside`, `back`) take a UI tree, the same JSON as every other mount point in [ui.md](ui.md#nodes), with the same events, `ui.update` and limits. Cinder asks for it with `bus.contributions` on a worker thread: the first time an instance draws, it draws without the plugin's UI (with nothing at all for `replace`), then again as soon as the answer comes.

The context the plugin gets says what is drawn:

```json
{ "view": "discord_desktop_voice::voice::go_live::GoLivePicker", "instance": "30064771075" }
```

```json
{ "element": "add-friend-send", "instance": "add-friend-send" }
```

A view's `instance` is the GPUI entity id of that view, so each open copy of a view keeps its own tree. A render closure's `instance` is the entity of the view that renders it.

At `replace`, a plugin that answers `null` or `[]` leaves the place empty. To give Discord's own back, it unsubscribes from the point.

`props` takes an object:

```json
{ "hidden": false, "opacity": 0.5, "colors": { "background-base-low": "#102030ff" } }
```

| Prop | Value |
| --- | --- |
| `hidden` | `true` hides it, as `hide` does |
| `opacity` | From `0` to `1` |
| `colors` | Theme token to `#rgb`, `#rgba`, `#rrggbb` or `#rrggbbaa`, for what the view's own render draws. Views only. Needs `theme.change` too, or Cinder ignores it with a line in the log |

Cinder asks for props once per point and keeps them. `views.refresh` asks again. An unknown prop fails the answer, with a line in Cinder's log.

## Capabilities

| Capability | Permission | Takes | Gives |
| --- | --- | --- | --- |
| `views.list` | none | `{}` | `{"views": [...], "closures": [...]}`: the full type names of every view and render closure Cinder can hook |
| `views.refresh` | `views.change` | `{"point": "view.<name>/props"}` | `{}`. Cinder asks plugins for the point's props again |

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `views.change` | Change, hide or replace any part of Discord's interface | Medium |

Every `view.` and `element.` point needs `views.change`. A plugin that also calls `ui.update` to change its tree later needs `ui.mount` too, and one that answers `colors` needs `theme.change`.

A manifest that replaces the screen share picker and hides an element:

```toml
name = "Share picker"
version = "1.0.0"
abi = 3
points = ["view.GoLivePicker/replace", "element.go-live-native-select/hide"]
permissions = ["views.change"]
```

## Other areas' points on views

An area can draw its own point at a view or element with `views.mount(point, target)` in native/views.calx: while a plugin subscribes to `point`, its UI goes at `target`, asked for and drawn as `point`, behind the area's own permission.

An area can also draw at a part: a function Discord calls through one pointer to build a piece of a view, which hands back its element. The target is `part.<name>/before` or `part.<name>/after`, and the UI goes beside the part in a row, or above and below `message_body` in a column. `part.message_body/replace` draws instead of the body, but only when a plugin drew something for that message; otherwise Discord's body stays. Views knows each part's arguments, so it tells plugins the ids they hold instead of the view's context. Plugins can't target parts themselves.

| Part | What it builds | Context |
| --- | --- | --- |
| `channel_header` | The toolbar at the right of a channel's header | `channel_id`, when the header is for a channel |
| `message_body` | A chat message's body under its author: text, attachments, embeds and notices | `message_id` |

The `message_body` part reads the message's id through its input, at the offsets the plan's `[views]` `message_body_input` and `message_body_id` give, before Discord builds the body. It redraws with the message's `RowView`, which views hooks while the part is in use. Views writes `views: part message_body drawn with N point(s)` to `native.log` the first time, or `views: message_body: no message id ...` when the id couldn't be read.

Discord builds the whole row as a deferred component. When a plugin contributes UI, views wraps that component and looks for the content column only during that wrapper's layout. It does not require a `chat-row-<id>` element. `/before` and `/after` go inside the column beside the avatar or gutter, within the row's hover area. `/replace` changes the body's children, leaving the author line and avatar alone. If the layout isn't recognised, Discord's content stays. The first few shapes and any unmatched layout are logged under `views: message row:` in `native.log`.

An area can also draw in each item of a list: a row is an element Discord draws once per item, with the item's id in its element id. The target is `row.<name>/before` or `row.<name>/after`, and the UI goes inside the element, as its first or last child. Views reads the id from the element id and tells plugins it as the row's key. The UI redraws with the view the item renders in. Plugins can't target rows themselves.

| Row | Element ids | View | Context |
| --- | --- | --- | --- |
| `message` | `message-content-<id>`, else `message-row-<id>` | `RowView` | `message_id` |

A row has two element ids, and Views uses the first once Discord has drawn it as a div. Until then it uses the second. Views writes which one it drew at to `native.log` the first time.

| Point | Drawn at | Permission |
| --- | --- | --- |
| `video.picker` | `view.GoLivePicker/replace` | `video.picker`, offered by video ([video.md](video.md#videopicker-planned-point)) |
| `ui.member_list` | `view.MemberListView/before` | `ui.mount` ([ui.md](ui.md#mount-points)) |
| `ui.user_popout` | `view.ProfileView/inside` | `ui.mount` |
| `ui.channel_header` | `part.channel_header/after` | `ui.mount` |
| `ui.message_body` | `part.message_body/replace` | `ui.mount` |
| `ui.message_accessory` | `part.message_body/after` | `ui.mount` |
| `ui.chat_background` | `element.chat-pane/back` | `ui.mount` |
| `ui.chat_panel` | `element.composer-area/before` | `ui.mount` |

## How it works

Phoenix calls each view's render through a pointer it reads from a table, never directly. Cinder hooks a view by swapping that one pointer for a small stub that calls Discord's render and then applies the plugin's change, and puts the pointer back when no plugin wants it. Elements work the same way through the pointer to Div's layout.

- Nothing is hooked until a plugin subscribes, so a view no plugin targets runs as Discord built it.
- A view hook takes effect for copies of the view made after it, which in practice is the next time its parent draws. Copies made while it was hooked keep calling the stub after the plugin unsubscribes, at the cost of one check, until Discord makes them again.
- While any element point is subscribed, every div's layout goes through one check of its id's length before anything else.
- A render closure is a function a view keeps and calls to draw part of itself, such as a modal's content. `view.<name>` matches closures defined in that type's code too, and their pointers change at once.
- A part is hooked the same way, through the one pointer its caller reads, and only while a point mounted on it is subscribed.
- A row is drawn from Div's layout, like an element. While a point mounted on a row is subscribed, the row's view is hooked too. GPUI lays out what a view built right after rendering it, so the last such view rendered is the one an item's element is in.

## Limits

- Only string ids (`ElementId::Name`) are matched. Integer, focus handle and source location ids aren't, and an id matches the element's own id, not its full path.
- An element has no wrapper, so its `before` and `after` UI goes inside it as its first or last child.
- `inside` needs the view's root to be a div. When it isn't, the UI goes after the view, with a line in the log.
- `back` needs a div too, and draws nothing without one, with a line in the log. Each node of the tree fills the div, later ones over earlier ones, and the div's children draw over them.
- Props are `hidden`, `opacity` and `colors` for now. Text and sizes aren't props yet.
- `colors` covers the elements a view's render builds. Child views draw later with the theme's own colours, and so does plugin UI drawn at the view.
- Element UI draws with the element's next layout. When an answer comes, Cinder redraws the view a point is in for views and closures, but not for elements.
- GPUI keeps the output of views that didn't change and doesn't render them again, so a change shows the next time the view renders.

## Inspector

The devtools inspector's feed (native/inspect.calx) comes from these hooks. While a plugin subscribes to `devtools.frame`, Cinder hooks every view and render closure and Div's prepaint, and reports each view that renders (by its root div) and each div with a string id, with its bounds in logical pixels. When the inspector closes, they're unhooked.

A view that GPUI keeps from an earlier frame isn't rendered or prepainted again, so its bounds aren't fresh: the inspector keeps listing it for 3 seconds after it was last drawn, with `age_ms` saying how old its entry is.

## Testing

To try a point in Discord without writing a plugin, set `CINDER_VIEWS_TEST` to a JSON file before starting Discord. Its `points` count as subscribed from the start, and `props` answers `props` points:

```json
{
  "points": ["view.GoLivePicker/replace", "element.go-live-native-select/hide"],
  "props": { "view.ChatPaneView/props": { "opacity": 0.5 } }
}
```

The UI for draw places comes from `CINDER_UI_FIXTURE` ([ui.md](ui.md#testing)):

```json
{
  "contributions": {
    "view.GoLivePicker/replace": [{ "plugin": "test", "tree": { "type": "text", "text": "Picker replaced" } }]
  }
}
```

`calx test -L build native/views.calx` runs a view and a closure through real hooks in-process, with stand-ins for Discord's functions. `calx test native/views_spec.calx` checks points and answers.

## In Cinder's code

| File | Holds |
| --- | --- |
| native/views_locate.calx | Finds every view's render pointer, the render closures, Div's layout and prepaint pointers and its id, style and children offsets. The plan's `[views]` table |
| native/views_spec.calx | Point names, places, props and contexts |
| native/views.calx | `start_views(plan, base, log)`, called from native/inject.calx after the plugin UI starts. The hooks, `views.list`, `views.refresh` and `mount` |
| native/views_rt.c | The state cell and the pointer swaps |
