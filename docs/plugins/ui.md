# Plugin UI

A plugin adds interface to Discord by answering a mount point with a UI tree: JSON that names Discord's own components and how they're laid out. Cinder draws the tree with Phoenix's GPUI and Mana functions, so it looks and behaves like the rest of Discord, follows the theme and zoom, and needs no web view.

```json
{
  "type": "column",
  "gap": 4,
  "children": [
    { "type": "text", "text": "Translated from Norwegian", "size": "xs", "color": "text-muted" },
    { "type": "text", "text": "Good morning, everyone", "markdown": true },
    {
      "type": "row",
      "gap": 8,
      "children": [
        { "type": "button", "label": "Show original", "variant": "secondary", "size": "sm", "on_click": "original" }
      ]
    }
  ]
}
```

## Reusable controls

`cinder dev build DIR` uses `CINDER_SDK` if set, then looks for `sdk.calx` in `DIR` and up to three parents, then beside Cinder and up to three parents. The Linux installer includes the SDK.

```calx
import sdk.{Node, back_button, flyout, row, segmented, slider, text}

fn timer(delay: f64, mode: String) -> Node {
    return flyout([
        row([back_button("close"), text("Delay")]).gap(6),
        segmented([("manual", "Manual"), ("auto", "Auto")], mode, "mode"),
        slider(0.0, 500.0, delay, "delay").label("Delay").step(10.0).suffix(" ms"),
    ], "close").key("timer")
}
```

Return the flyout at `ui.chat_panel`. A button sends a click, the segmented control sends a string, and the slider sends a number. Return `render(timer(...))` to refresh this instance. While `e.dragging()` is true, preview the value without saving. On release or a single click, save it. To close, return `answer_ui([("render", Json.Null)])` and stop contributing the panel. See [ui_mounts](../../examples/plugins/ui_mounts/plugin.calx) for a working example.

In `ui.chat_panel` flyouts Cinder fades the highlight in over 90 ms and out over 120 ms for clickable rows, tiles, icon controls, switch rows, slider tracks, segments and picker controls. Selected options keep their selection color. Disabled controls and clipped picker rows do not highlight. This is local visual feedback, not an `on_hover` callback. Without native element bounds the controls keep their static appearance.

| SDK | Contract |
| --- | --- |
| `flyout(children, on_close)` | A single `column` root with `role: "flyout"` at `ui.chat_panel`. Dismisses on Escape or outside press. |
| `composer_flyout(children, on_close)` | Same mount, dismissal and events as `flyout`, sized like the GIF picker. A 556 px panel with 530 px of usable width (`COMPOSER_CONTENT`). Direct slider, segmented, swatch and search picker children fill that width unless given a width. Use `flyout` for smaller panels. Without native drag support, sliders use step buttons. |
| `flyout_header(title, back, close, compact = false)` | A title between Back and Close in a `ui.chat_panel` flyout. `compact: true` uses `sm` instead of `md` and tighter spacing, keeping both click targets. Each sends `click` to its handler. |
| `choice_row(symbol, label, value, on_click, compact = false)` | In a `ui.chat_panel` flyout, shows an icon, label, trailing value and chevron. The row sends one `click`. The labels stay readable without icons. Compact rows are 30 px high. |
| `toggle_row(label, checked, on_change, compact = false)` | Single-line label with a trailing switch. The switch sends `change` with a boolean. Compact rows are 30 px high. Outside a flyout the switch keeps its native feedback. |
| `search_picker(options, value, on_change, placeholder = "Search")` | One direct child of a `flyout` at `ui.chat_panel`. Pass 1 to 200 `(value, label, detail)` strings as triples. The list scrolls under a fixed search field. Filtering and scrolling stay local. Only choosing an item sends `change` with its string value. Use ordinary `select` outside a flyout. |
| `grouped_picker(options, value, on_change, placeholder = "Search", compact = false)` | Same mount and events as `search_picker`. Pass `PickerOption` entries with unique `value`, `label`, optional `detail`, `section` heading, and a short `prefix` or bundled `icon`. Compact search and result rows are 30 px instead of 35. Search matches the value, prefix, label and detail, hiding headings. Without native scrolling, narrow the results with search. |
| `inline_accessory(children, on_click)` | One root row at `ui.message_accessory`. Sends `click` with the message context. Sits beside the native text on recognized single-body rows. With multiple accessories, replacement bodies or other layouts it goes below instead. |
| `password_input(value, on_change)` | A masked `text_input` at any general tree mount. The stand-in is read-only and emits no events. For an editable setting use a `text` field with `secret = true` in the manifest. |
| `text_button(label, handler, compact = false)`, `back_button(handler)` | Both send `click`. Compact text buttons have 12 px labels and 30 px targets. The back arrow comes from Cinder, not plugin files. |
| `add_button(handler, caption = "", dashed = false)` | Clickable row with a 24 px plus. `dashed: true` uses an 18 px plus and a dashed outline. Set pixel width and height on the tile. Without absolute layout or pixel dimensions it keeps the plus and click target without the outline. |
| `image(src).cover(aspect, zoom, x, y)` | Source aspect and optional zoom (0.1 to 8, default 1) and focus (0 to 1). Without an aspect, falls back to centered cover. |
| `image(src).backdrop("files:path")` | On local cover images below 1x zoom, fills exposed space with a second local cover image. Use `background` for a solid fill. No events. Ignored when the host cannot position the image. |
| `image(src).gradient(start, end)` | Two hex colors, top to bottom, behind a zoomed-out cover image. Ignored at or above cover size. No events. |
| `swatches(options, value, on_change)` | A segmented palette of `(value, hex color)` pairs. Sends the selected string value. At `ui.chat_panel` it draws color chips. Hosts without swatch rendering show the hex labels. |
| `image(src).message_style(mode, strength, tint, names_inside)` | On a root `ui.chat_background` image. Modes: `grouped`, `separate`, `sides`, `rows`, `fade`, `glass`. Strength is 0 to 1 (default 0.95), tint defaults to false, names inside defaults to true. No events. Omit to keep normal messages. Older hosts reject unknown properties. |
| `crop_preview(picture, handler, match_chat: true)` | A row with `role: "chat_crop"` fitting the chat within the picture's width and height. Omit `match_chat` for a fixed `crop`. Inside a flyout, dragging sends `{x, y}` percentages from 0 to 100. Divide by 100 for `cover`. |
| `chat_status(glyph, children)` | A single `row` root with `role: "chat_status"` at `ui.message_body`. Cinder aligns the glyph with avatars and adds the message timestamp. The first notice gets 12 px above it. Adjacent notices stay compact. |
| `message_content(children)` | A single nonempty `column` root at `ui.message_body`. Replaces both caption and media on recognized rows, preserving author, reply, toolbar and footer. On unfamiliar layouts native media stays. Child events work as in `column()`. |
| `update_tree(point, instance, tree)` | Replace a contribution with `node.json()`, `nodes(list)` or `Json.Null`. Use `update` for a single node. |

Keys identify nodes, not roles. Give repeated controls distinct keys if their order can change.

Message styling follows the viewer's Discord theme. Cinder matches the pane's fills and inherited text color against the local palettes, then uses `chat-background`, falling back to `background-base-low` or the pane's own fill. A black or white backing alone doesn't change the window's last color. Tint uses `background-surface-high` when it is distinct and on the same light or dark side. Only the style settings are shared.

The chat keeps its surface color while a flyout is open. Cover images use that surface behind transparent areas. Restored messages follow the chat's style, while `chat_status` notices stay unboxed.

`sides` puts your text on the right. `glass` uses a translucent surface with `border-subtle`, not a live blur. `fade` shades the wallpaper itself and ignores tint and name placement. An unrecognized row layout keeps Discord's original rendering.

## How it works

1. Discord draws something with a mount point, for example a message.
2. Cinder asks every enabled plugin that subscribes to that point and holds `ui.mount` for its contribution, through `bus.contributions(point, context)`. The context says what's being drawn, for example the message's id and channel.
3. A plugin answers with a node, a list of nodes, or `null` for nothing.
4. Cinder checks the tree, keeps it for that instance (that message), and draws it each frame from the kept copy. It doesn't ask the plugin again on every frame.
5. When someone uses an element with a handler, Cinder calls `bus.ui_event(plugin, handler, event)`. The plugin can answer with a new tree for that instance.

A context menu asks while Discord builds it, so a plugin has 50 ms (`bus.FILTER_MS`) to answer a `menu.*` point. Every other point asks on a worker thread: the instance draws without the plugin's part the first time, and again as soon as the answer comes.

An instance is one place a point is drawn: one message, one channel's composer, one user's popout. Its id is in the context as `instance`.

A tree that fails the checks is left out and the reason goes to Cinder's log (`~/.cache/cinder/native.log`) with the plugin's name. The rest of Discord, and other plugins' contributions, still draw.

## What draws as Discord's own components

The schema below is the whole contract, and a tree that follows it is accepted everywhere. Some types don't have their Discord component wired yet, so Cinder draws them with a stand-in for now and logs `ui: <type> is drawn with a stand-in for now` once per type. A plugin doesn't need to change when a stand-in is replaced.

| Types | Drawn with |
| --- | --- |
| `row`, `column`, `spacer` | GPUI flex containers: `gap`, `padding`, `align`, `justify`, `wrap`, sizes, `background`, `radius` |
| `text`, `heading` | Mana Text, with the closest text style to `size` and `weight`, in the `color` token |
| `button` | Mana Button in its `variant` |
| `switch` | Mana Switch, with `label` and `description` |
| `checkbox` | Mana's checkbox before its `label` and `description`. A click anywhere on the row toggles it |
| `radio_group` | A column of options, each with Mana's radio mark before its `label` and `description`. A click on an option that isn't picked fires `on_change` |
| `divider` | Mana Divider |
| `progress` | A track and a fill in `background-mod-strong` and `background-brand` |
| `segmented` | A row of equal-width choices with the selected value highlighted |
| `menu_item`, `menu_separator` | Discord's context menu items, with `icon` and `checked` |
| `icon_button` at `ui.composer_button` | Discord's composer button, with an animated icon (see below) |

Stand-ins:

- `select`, `tabs`: a row of buttons, the chosen one in `primary`. A click fires `on_change` with that option's `value`.
- `checkbox` and `radio_group`, on a Discord build where Cinder can't find Mana's checkbox and radio marks: a switch, and a column of buttons.
- `slider`: a track in chat panels. Elsewhere, buttons step `value` down and up by `step`, with the value between them.
- `text_input`, `text_area`: the `value`, or the `placeholder`, as muted text. Typing isn't possible yet.
- `image` with a `files:` source: GPUI's own image. Other `image`s, and `avatar`: the `alt` text, or nothing.
- `icon`: `ArrowLeft`, `Translate`, `Settings`, `Send`, `Read`, `Check`, `Selected`, `ChevronRight`, `Star`, `Close`, `Search` and `Off` have bundled artwork. Other names have no stand-in.
- `icon_button` outside the composer: a clickable glyph for the bundled icons except `ArrowLeft`, otherwise a button with its `label`.
- `tooltip`, `popover`: their `child` alone.
- `spinner`, a `button` with `loading`: an ellipsis.
- `markdown: true`: bold and inline code, and headings in bold, lists, quotes and code blocks on lines of their own. Italics, strikethrough, spoilers, mentions and emoji show as plain text, and links as their text.
- `scroll`: not scrolled.
- Menu items' `hint`, `danger` and `children` are ignored, and a click on a checkbox item closes the menu.

## Nodes

Every node is an object with a `type`. A string where a node is expected is a `text` node with that text.

### Properties every node takes

| Property | Type | Default | Does |
| --- | --- | --- | --- |
| `type` | string | required | The node's kind, from the tables below |
| `key` | string | its index | Names the node among its siblings. Keep keys stable so a re-render keeps what's typed in a text input, a select that's open, and hover state. Up to 64 characters |
| `width`, `height` | length | `"auto"` | Size |
| `min_width`, `min_height`, `max_width`, `max_height` | length | none | Size limits |
| `grow` | number | 0 | Share of the free space along the parent's direction |
| `shrink` | number | 1 | How much it gives up when space runs out |
| `padding` | edges | 0 | Space inside the border |
| `margin` | edges | 0 | Space outside the border |
| `background` | color | none | Fill |
| `border` | `{ "width": number, "color": color }` | none | Border on all sides |
| `radius` | number | 0 | Corner radius |
| `opacity` | number | 1 | 0 to 1 |
| `tooltip` | string | none | Discord's tooltip on hover |
| `hidden` | bool | false | Leaves the node out without changing keys |
| `disabled` | bool | false | Controls only: shown disabled, handlers don't fire |
| `on_hover` | handler | none | Fires with `true` when the pointer enters and `false` when it leaves |

Values:

- **length**: a number of pixels at 100% zoom, `"50%"` of the parent, `"fill"` (100%), or `"auto"`. Cinder scales pixels with Discord's zoom.
- **edges**: a number for all sides, `[vertical, horizontal]`, or `[top, right, bottom, left]`.
- **color**: one of Discord's color tokens, so it follows the theme, or `#RRGGBB` / `#RRGGBBAA`. Tokens: `text-default`, `text-muted`, `text-subtle`, `text-strong`, `text-link`, `text-brand`, `text-positive`, `text-warning`, `text-critical`, `text-feedback-positive`, `text-feedback-warning`, `text-feedback-critical`, `text-feedback-info`, `icon-default`, `icon-muted`, `icon-subtle`, `icon-strong`, `icon-link`, `icon-brand`, `background-default`, `background-brand`, `background-feedback-mod-positive`, `background-feedback-mod-warning`, `background-feedback-mod-critical`, `background-feedback-mod-info`, `border-default`, `border-subtle`, `border-muted`, `border-strong`, and the rest of the tokens in [theme.md](theme.md).
- **handler**: a name the plugin picks, 1 to 64 characters from `A-Z a-z 0-9 _ . : -`. Cinder sends it back in the event.
- **icon**: the name of one of Discord's icons, such as `Clock`, `Settings`, `Microphone`, `Language`, `Download`. `cinder icons` (devtools) lists them for the running build.

### Layout

| Type | Properties | Draws |
| --- | --- | --- |
| `row` | `children`, `gap`, `align`, `justify`, `wrap`, `scroll`, `on_click` | Children left to right |
| `column` | `children`, `gap`, `align`, `justify`, `wrap`, `scroll`, `on_click` | Children top to bottom |
| `spacer` | | Takes the free space in its row or column (`grow: 1`) |

- `children`: a list of nodes.
- `gap`: pixels between children.
- `align`: cross-axis alignment, `start`, `center`, `end`, `stretch` or `baseline`. Default `stretch` for columns, `center` for rows.
- `justify`: main-axis placement, `start`, `center`, `end`, `between`, `around` or `evenly`. Default `start`.
- `wrap`: `true` lets children wrap onto more lines.
- `scroll`: `none`, `x`, `y` or `both`. A scrolling container needs a size limit on that axis, for example `max_height`.
- `on_click`: a click anywhere on the row or column fires it as a `click` with value `null`, and the pointer is a hand over it. Keep buttons out of a clickable row, since a click on one may reach both.

### Text

| Type | Properties | Draws |
| --- | --- | --- |
| `text` | `text`, `size`, `weight`, `color`, `truncate`, `markdown`, `align`, `selectable` | A run of text |
| `heading` | `text`, `level`, `color` | A heading in Discord's heading style, `level` 1 to 3 |

- `size`: `xs` (12), `sm` (14), `md` (16, default), `lg` (20), `xl` (24), or pixels.
- `weight`: `normal` (default), `medium`, `semibold` or `bold`.
- `color`: a color. Default `text-default`. Text takes `text-default`, `text-strong`, `text-muted`, `text-subtle`, `text-link`, `text-brand`, and `text-critical`, `text-positive` and `text-warning` (or their `text-feedback-` names); any other color draws as `text-default`.
- `truncate`: `true` for one line with an ellipsis, or the most lines to show.
- `markdown`: `true` draws the text with Discord's message markdown: bold, italics, links, code, spoilers, mentions and emoji. Links open through Discord's link warning.
- `align`: `start` (default), `center` or `end`.
- `selectable`: `true` lets people select and copy the text.

### Controls

Every control takes `disabled`. Values in the tree are the truth: a switch shows `checked` as the tree has it, and a plugin that wants it to flip answers the `on_change` event with a tree that has the new value. A text input is the exception: what's typed stays in the input until the plugin sends a different `value`.

| Type | Properties | Event value |
| --- | --- | --- |
| `button` | `label`, `variant`, `size`, `icon`, `loading`, `on_click` | none |
| `icon_button` | `icon`, `label`, `variant`, `size`, `side`, `on_click` | none |
| `switch` | `checked`, `label`, `description`, `on_change` | bool |
| `checkbox` | `checked`, `label`, `description`, `on_change` | bool |
| `radio_group` | `options`, `value`, `on_change` | the option's `value` |
| `text_input` | `value`, `placeholder`, `max_length`, `password`, `on_change`, `on_submit` | the text |
| `text_area` | `value`, `placeholder`, `max_length`, `rows`, `on_change`, `on_submit` | the text |
| `select` | `options`, `value`, `placeholder`, `multiple`, `on_change` | the option's `value`, or a list with `multiple` |
| `slider` | `label`, `min`, `max`, `step`, `value`, `suffix`, `markers`, `on_change` | number, without the display suffix |
| `segmented` | `options`, `value`, `on_change` | selected option's string value |
| `tabs` | `tabs`, `value`, `on_change` | the tab's `value` |

- `variant` of a button: `primary` (default), `secondary`, `critical`, `critical-secondary`, `active` (green, as Discord's Join), `overlay`, `overlay-secondary` or `expressive`. An `icon_button` defaults to `secondary`.
- `size`: `xs`, `sm` or `md` (default). `xs` and `sm` are Discord's small button, 24 pixels tall.
- `icon_button`'s `label` is its tooltip and the name screen readers say. It's required.
- `options`: a list of `{ "value": string, "label": string, "description"?: string, "icon"?: icon, "disabled"?: bool }`.
- `tabs`: a list of `{ "value": string, "label": string }`. Tabs only switch `value`; the plugin answers `on_change` with the content for the new tab.
- `on_change` of a text input fires as people type, at most every 150 ms. `on_submit` fires on Enter in a text input and Ctrl+Enter in a text area.
- In a chat flyout, sliders and draggable crop previews send `on_change` with `context.dragging` set to `true` while dragging. Use those values for previews. Save the value when `dragging` is `false` (release) or absent (click).
- `markers`: slider values to mark under the track.

### Images and icons

| Type | Properties | Draws |
| --- | --- | --- |
| `image` | `src`, `width`, `height`, `fit`, `focus`, `zoom`, `aspect`, `radius`, `alt`, `grayscale` | Set `grayscale: true` to draw a local image in grey without changing the file |
| `avatar` | `user` or `src`, `size`, `status` | A round avatar |
| `icon` | `name`, `size`, `color` | One of Discord's icons |

- `src` of an image:
  - `https://...`: loaded from the internet. Needs the `ui.remote_images` permission. Discord's media proxy URLs and attachment URLs don't.
  - `plugin:path/in/plugin.png`: a file the plugin ships next to its module.
  - `files:path/in/files.png`: a file in the plugin's own files folder ([media.md](media.md)), such as one `media.fetch` saved or the plugin wrote. Letters, digits, `.`, `_` and `-` in parts joined by `/`. GPUI reads and decodes it off the main thread and plays a GIF. GPUI keeps the first answer for a path, so write a new picture under a new name.
  - `data:image/png;base64,...`: the bytes themselves, up to 4 MiB. PNG, JPEG, GIF, WebP and SVG.
- `fit`: `cover` (default), `contain` or `fill`.
- `focus`, `zoom` and `aspect` crop a `cover` image the same way in any box shape. `aspect` is the picture's own width over its height, and Cinder needs it to place the picture. `zoom` ranges from 0.1 to 8 relative to the size that covers the box (default 1). `focus`, `[x, y]` with each 0 to 1 (default `[0.5, 0.5]`), is the point of the picture that sits as far across and down the box as it is across and down the picture: `[0, 0]` keeps the top left corner in view. Without `aspect`, the picture is centred at zoom 1.
- `user` of an avatar: a user id as a string. Cinder draws that user's avatar as Discord has it, with their avatar decoration left off.
- `size` of an avatar: 16, 20, 24, 32, 40, 56, 80 or 120. Default 32.
- `status`: `online`, `idle`, `dnd`, `offline` or `none` (default).
- `size` of an icon: pixels, default 20. `color` defaults to `icon-default`.

### Other elements

| Type | Properties | Draws |
| --- | --- | --- |
| `divider` | `vertical` | A line between things |
| `tooltip` | `text`, `child` | `child` with a tooltip. The same as the `tooltip` property, for a node that is already a wrapper |
| `popover` | `child`, `content`, `open`, `placement`, `on_close` | `content` in a popover anchored to `child` while `open` is true |
| `progress` | `value`, `color` | A progress bar. `value` is 0 to 1; leave it out for one that runs without end |
| `spinner` | `size` | Discord's loading spinner, `sm`, `md` (default) or `lg` |

- `placement`: `top`, `bottom` (default), `left` or `right`.
- `on_close` fires when the popover is dismissed: Escape, a click outside, or its anchor leaving the screen. The plugin answers with `open: false`.

### Menu items

The `menu.*` points take menu items. A context menu draws them after Discord's own items, below a separator, unless they have `before`.

| Type | Properties | Draws |
| --- | --- | --- |
| `menu_item` | `label`, `icon`, `hint`, `danger`, `checked`, `children`, `before`, `deleted_message`, `on_click` | An item. With `children`, a submenu. With `checked`, a checkbox item |
| `menu_separator` | | A line between items |

- `hint`: short muted text on the right, such as a shortcut.
- `danger`: `true` draws it in Discord's critical color.
- `checked`: `true` or `false` makes it a checkbox item, drawn with a check mark when `true`. The event is a `click` whose value is the new state, a bool. The menu asks the plugin again each time it opens, so answer with the new state then.
- `icon`: one of the icon names in the plan's `[icons]` table, such as `Copy`, `Image`, `Link`, `Download`.
- `before`: the id of one of Discord's items. The item goes right before it, or last when the menu doesn't have it. The message menu's ids include `reply`, `copy-text`, `mark-unread`, `copy-link`, `share-link` and `message-details`.
- `deleted_message`: on `menu.message`, a plugin with `gateway.intercept` can set this to `true` for a deletion it kept locally. On supported builds the menu keeps Copy Text, the plugin's actions and Copy Message ID, when available. Other messages keep the normal menu.
- A click closes the menu.

## Events

A handler fires `bus.ui_event(plugin, handler, event)`. The event is:

```json
{
  "point": "ui.message_accessory",
  "instance": "1312345678901234567",
  "context": { "message_id": "1312345678901234567", "channel_id": "1300000000000000000" },
  "key": "0/2/0",
  "event": "click",
  "value": null
}
```

- `key`: the path of keys from the contribution's root to the element, joined with `/`.
- `event`: `click`, `change`, `submit`, `hover` or `close`.
- `value`: what the table above says for that control, or `null`.

The plugin may answer with an object:

| Member | Does |
| --- | --- |
| `render` | A new tree for this instance. Only the view showing it draws again |
| `close_menu` | `true` closes the context menu after a checkbox item. Has no effect yet, since every click closes the menu |
| `close_modal` | `true` closes the modal the event came from |
| `toast` | A toast to show, as in `ui.toast` |

Events go to the plugin one at a time, in order. A plugin that takes longer than 2 seconds (`bus.UI_MS`) to answer an event has the event dropped and a line in the log. After a click, Discord waits up to 250 ms for the answer so its toast and new tree show at once; an answer that comes later still applies when it arrives.

## State and updates

Cinder keeps each instance's last tree, so scrolling a message away and back doesn't ask the plugin again. To change what's shown without an event, a plugin calls the `ui.update` capability:

```json
{ "point": "ui.message_accessory", "instance": "1312345678901234567", "tree": { "type": "text", "text": "Done" } }
```

- `point` is one the plugin's manifest lists and holds the permission for, as subscribing needs. At `ui.settings`, `instance` is the plugin's own name. Anything else fails.
- `tree: null` removes the contribution from that instance.
- `"instance": "*"` with a tree puts that tree in every instance. With `tree: null` it drops every kept tree of this plugin at that point, and Cinder asks again the next time each instance draws.
- A tree for an instance that hasn't drawn yet is kept for its first draw, so it shows on that first frame. Cinder still asks the plugins then, and the tree stays up until they answer.

Only the views showing that instance draw again. A message accessory update redraws that message, not the chat.

## Mount points

Each point is a `bus.contributions` point that `start_ui()` offers with the permission `ui.mount`; a manifest can list them one by one or as `menu.*` and `ui.*`. `instance` is always in the context. Ids are strings, since they don't fit JavaScript's numbers.

| Point | Where | Context | Takes | Drawn |
| --- | --- | --- | --- | --- |
| `menu.message` | A message's context menu | `message_id`, `channel_id` | menu items | yes |
| `menu.user` | A user's context menu, also a DM's entry in the DM list | `user_id` | menu items | yes |
| `menu.channel` | A server channel's context menu in the channel list | `channel_id` | menu items | yes |
| `menu.server` | A server's context menu | `guild_id` | menu items | yes |
| `menu.image` | The message menu of an image | the image, see below | menu items | yes |
| `menu.link` | The message menu of a link | `url`, `message_id`, `channel_id` | menu items | yes |
| `menu.attachment` | The message menu of an attachment | the attachment, see below | menu items | yes |
| `ui.composer_button` | The buttons at the right of the message box | `channel_id` | `icon_button` nodes | yes |
| `ui.message_body` | Instead of a message's text, or `message_content()` to include attachments | `message_id`, `channel_id` | any node | yes |
| `ui.message_accessory` | Below a message's body, with its embeds and attachments | `message_id`, `channel_id` | any node | yes, not yet checked in Discord |
| `ui.message_toolbar` | Before Discord's actions when its hover toolbar is present | `message_id`, `channel_id` | `icon_button` nodes | recognized floating toolbar layouts only |
| `ui.channel_header` | The buttons at the right of the channel's header | `channel_id` | `icon_button` nodes | yes, not yet checked in Discord |
| `ui.user_popout` | The end of a user's profile (`ProfileView`) | `view` for now, `user_id` planned | any node | yes |
| `ui.member_list` | Above a channel's member list (`MemberListView`) | `view` for now, `channel_id` planned | any node | yes |
| `ui.chat_background` | Behind the messages and composer (`chat-pane`) | `channel_id` | any node, each filling the pane | yes |
| `ui.chat_panel` | Above the message box (`composer-area`) | `channel_id` | any node | yes |
| `ui.settings` | The plugin's own settings page | `plugin` | any node, see below | yes |

"Not yet" points take contributions and events like the rest; Cinder doesn't draw them inside Discord until their views are hooked. `guild_id` and `author_id` aren't in message contexts yet.

`ui.channel_header` goes after Discord's own buttons in the header, in a row, through the views area's `channel_header` part ([views.md](views.md#other-areas-points-on-views)). It's drawn only in a channel's header, so `channel_id` is always there.

`ui.message_body` and `ui.message_accessory` are drawn for each message through the views area's `message_body` part ([views.md](views.md#other-areas-points-on-views)), which reads the message's id as Discord builds its body. `ui.message_accessory` goes under the body, inside the message's row where Discord's own embeds go, so it lines up with the text and is part of the row's hover; each plugin's nodes go in a column. Don't add a left margin for the avatar. `ui.message_body` replaces the body when a plugin's tree isn't empty, and Discord's own body stays for every message the plugin returns nothing for, so return `null` for messages you don't change. When more than one plugin draws for the same message, their nodes go in a column. `channel_id` is the channel the state cache ([network.md](network.md#statemessages)) holds the message in, and it's missing when the cache doesn't have it. The context is `{ "instance", "message_id" }` then, and the plugin is asked again once the id is found.

`ui.chat_background` covers the chat pane down to the bottom edge, behind the composer, through the views area's `back` place ([views.md](views.md#points)). Its context is the channel Discord shows, and `instance` is that channel's id, so a plugin is asked again when the user switches channels and redraws one channel with `ui.update` on its id. Each node fills the pane, later ones over earlier ones, with `width` and `height` at `100%` unless the node sets them. The pane clips the image. Nothing is drawn when the plugin's tree is empty.

`ui.chat_panel` has the same context as `ui.chat_background`. Its nodes stack above the input inside the composer, which reserves space for them below the messages. A single root with `role: "flyout"` floats above the right edge of the input instead. Give that row or column an `on_close` handler. Escape or a press outside the sheet dismisses it and sends `close`. The outside press still reaches its target. Return `null` while the panel is closed. Older trees using `chat-flyout`, `crop`, `chat-crop` or `chat-status` as keys are still recognized on their original mounts.

`ui.user_popout` and `ui.member_list` are drawn through the views area ([views.md](views.md)), so their context is that of a view for now: `view` (the view's Rust type) and `instance` (its entity id). The ids are added once Cinder reads them from each view.

An image's and an attachment's context (from native/media_target.calx) has `url`, `proxy_url`, `message_id`, `channel_id`, `kind` (`attachment`, `embed`, ...: the part of Discord's media id before the colon), `id`, and where Discord has them `attachment_id`, `filename`, `content_type`, `description`, `width`, `height`, `size` and `urls` (every URL for it). The same right-click asks `menu.message` too, so a plugin can add an item to either.

The group DM list's menu isn't hooked, so `menu.channel` doesn't reach group DMs.

Modals and toasts aren't points: a plugin opens them with capabilities.

### Composer buttons

Each `icon_button` a plugin gives `ui.composer_button` is its own button next to Discord's, with the `label` as its tooltip. It goes after Discord's buttons, or with `"side": "start"` before them. The `icon` is one of Discord's animated composer icons: `AppsIcon`, `EndCall`, `Gif`, `Gift`, `Headphones`, `Microphone`, `Screenshare`, `Settings`, `Soundboard`, `Sticker`, `Video` or `Waveform`, or `Translate`, `TranslateOn` and `Wallpaper`, which Cinder draws. Any other name gets Cinder's icon. A click fires its `on_click` with the composer's context, and a `render` answer swaps the button, for example to `EndCall` while recording.

While a plugin answers a click on its composer button, it can act on that composer with two capabilities:

- `composer.open_menu` (`{ "channel_id": "...", "items": [menu items] }`) opens a menu anchored to the button, in Discord's own popover, as the "+" button does. It takes the same `menu_item` and `menu_separator` nodes as the `menu.*` points, at most 32. Calling it again from the same button while its menu is open closes the menu, as a second click on "+" does.
- `composer.insert` (`{ "channel_id": "...", "text": "..." }`) puts text at the caret and focuses the message box. At most 8192 bytes.

A click on an item of that menu is an event at `ui.composer_button` with the composer's `instance` and context, and a `key` of `menu/` and the item's key, such as `menu/0`. The menu closes on the click. While answering it, the plugin can call either capability again: `composer.open_menu` opens a new menu at the same button, for example a list of choices for the item that was clicked.

Both capabilities work only while the plugin answers a click in that channel's composer, within the 250 ms Discord waits for the answer. At any other time, or for another channel, they fail with the reason. Cinder does what they ask once the answer is in.

Cinder's own composer menu of ABI 2 items stays for older plugins.

### Settings page

Every plugin whose manifest declares settings gets a settings page, opened from its card on Cinder's Plugins page. Cinder draws the page from the manifest's `[[settings]]` ([host.md](host.md)), so most plugins write no UI for it. Each setting shows its `label`, its `description` in muted text, and a control (native/ui_settings.calx):

| Setting `type` | Control |
| --- | --- |
| `switch` | switch, with the `description` under the `label` |
| `text` | text input; `multiline` gives a text area; `placeholder` |
| `number` | slider over `min` to `max` by `step` (1 when not given) |
| `select` | select of its `options`; `multiple` allows several |
| `color` | swatch of the color, and a text input |
| `keybind` | text input |
| `list` | text area with one item a line, at most `max_items` |
| `section` | heading, with its `description` under it |

These use the stand-ins listed above for now, so a `number` is a `-` value `+` stepper and a `select` is a row of buttons, and `text`, `color`, `keybind` and `list` show their value without being editable yet.

The page reads and writes through the host's capabilities: `settings.schema { plugin }` gives the settings as the manifest has them with defaults filled in, `settings.get { plugin }` the values by key, and `settings.set { plugin, key, value }` checks and saves one and sends the plugin a `settings.changed { key, value }` event. A change on the page saves at once; when the host turns a value down, the page shows why in a toast and keeps the saved value. The page asks again each time it opens, so it never shows old values.

A plugin that subscribes to `ui.settings` can add its own nodes after Cinder's, for example a "Clear cache" button. It's asked with `instance` and `plugin` set to its own name, and only its own nodes show on its page. The page opens only for plugins whose manifest declares settings.

## Capabilities

| Capability | Permission | Takes | Gives | Available |
| --- | --- | --- | --- | --- |
| `ui.update` | `ui.mount` | `{ point, instance, tree }` | `{}` | yes |
| `ui.toast` | `ui.toast` | a toast | `{}` | yes |
| `ui.modal.open` | `ui.modal` | a modal | `{ "modal": id }` | not yet |
| `ui.modal.update` | `ui.modal` | `{ modal, ...modal }` | `{}` | not yet |
| `ui.modal.close` | `ui.modal` | `{ modal }` | `{}` | not yet |
| `composer.insert` | `ui.mount` | `{ channel_id, text }` | `{}` | yes, while answering a composer click |
| `composer.open_menu` | `ui.mount` | `{ channel_id, items }` | `{}` | yes, while answering a composer click |
| `messages.show` | `messages.show` | `{ channel_id, message_id, content }` | `{}` | yes, not yet checked in Discord |

The SDK (`sdk.calx`) wraps `ui.update` and `ui.toast` as `update(point, instance, node)` and `toast(text, kind)`, and the composer's two as `open_composer_menu(channel_id, items)` and `insert_text(channel_id, text)`.

`messages.show` changes the text a message shows on this client, the way Discord's own Translate does. Discord draws the new `content` in the message's place with its own markdown, so mentions, emoji, links and timestamps work, and attachments and embeds stay. Nothing goes to Discord and nobody else sees it. The message shows what was sent again when it's edited, when Discord loads the channel again, or when the plugin shows the original content the same way. `content` is at most 16384 bytes, and the ids are strings. Cinder does it on Discord's main thread through Discord's own client (native/message_show.calx), from the plan's `[messages]` table. On a build where that isn't found, the call fails and the plan's problems say so.

A modal:

```json
{
  "title": "Record a voice message",
  "size": "small",
  "body": { "type": "column", "gap": 8, "children": ["..."] },
  "actions": [
    { "type": "button", "label": "Cancel", "variant": "secondary", "on_click": "cancel" },
    { "type": "button", "label": "Send", "on_click": "send" }
  ],
  "on_close": "closed"
}
```

- `size`: `small`, `medium` (default) or `large`.
- `body`: any node. `actions`: buttons along the bottom, right to left in Discord's order (the last one is the main action).
- Escape and the close button fire `on_close` and close it. Events from a modal have `point` `ui.modal` and `instance` the modal's id.

A toast:

```json
{ "text": "Saved 3 images", "kind": "success" }
```

- `kind`: `info` (default), `success` or `error`. All three show in Discord's success style for now.
- A toast shows at once after a click. One from `ui.toast` at another time shows when Discord next draws a chat's message box, so it waits while no chat is open.

## Permissions

| Permission | Shown to people |
| --- | --- |
| `ui.mount` | Add buttons, menu items and panels to Discord |
| `ui.modal` | Open dialogs |
| `ui.toast` | Show short notices |
| `ui.remote_images` | Load images from the internet, which lets the image's server see your IP address |
| `messages.show` | Change how messages read on your screen, for you only |

## Limits

- A contribution is at most 256 KiB of JSON, 2,000 nodes and 32 levels deep.
- A `text` is at most 4,000 characters, a label at most 200.
- `data:` images are at most 4 MiB, and a plugin's images in use at once at most 32 MiB.
- At most 8 composer buttons, 4 toolbar buttons and 4 channel header buttons per plugin.

Over a limit, the contribution is left out with a line in the log.

## Drawing a point from Cinder's own hooks

Code inside libcinder that hooks a view's render (the views area, a native plugin's host side) draws plugins' trees for a point with one call from `native/ui_mount.calx`, on the main thread inside the render:

```calx
pub fn draw_mount(point: String, instance: String, context: String, entity: u64, window: u64, cx: u64, out: u64) -> bool
pub fn draw_mount_column(point: String, instance: String, context: String, entity: u64, window: u64, cx: u64, out: u64) -> bool
```

- It writes one `AnyElement` holding every plugin's nodes, in a row (or a column), to `out` and gives `true`, or gives `false` and leaves `out` alone when there's nothing to draw yet.
- `context` is the JSON the plugins get, and `instance` is the key Cinder keeps the trees under. `entity` is the view's entity id: when an answer or an update comes, Cinder redraws that entity through `MainPoster`.
- The point needs a `bus.offer` (with `ui.mount`) from the caller's start function.
- While a mount is asked again (its context changed, or a settings page reopened), its last trees stay drawn until the answer comes.
- A plugin that was too busy or too slow to answer for a mount is asked again after 0.1 s, then after twice as long each time, up to eight times. What it drew there before stays meanwhile. Menus aren't: they show what came in time.

The Plugins page draws a plugin's settings page with:

```calx
pub fn draw_settings_page(plugin: String, entity: u64, app: u64, out: u64) -> bool
```

`entity` is the settings view's entity and `app` the App. It gives `false` until the first answer is in, and when the plugin has nothing to show.

## Testing

`make test-ui` builds the test plugin in [examples/plugins/ui_mounts](../../examples/plugins/ui_mounts), runs it in the plugin host outside Discord (tests/ui_e2e.calx), and checks that every point's contribution and every answer reads as this page says.

To see a point's items in Discord without writing a plugin, set `CINDER_UI_FIXTURE` to a JSON file before starting Discord:

```json
{
  "contributions": { "menu.message": [{ "plugin": "test", "tree": { "type": "menu_item", "label": "Test", "on_click": "t" } }] },
  "replies": { "t": { "toast": { "text": "Clicked" } } }
}
```

Each click on a fixture item is logged as `ui: fixture event {...}`, with the event a plugin would get.

## Example

A plugin that adds a "Translate" item to the message menu and shows the result under the message:

```json
// menu.message
[{ "type": "menu_item", "label": "Translate", "icon": "Language", "before": "copy-text", "on_click": "translate" }]
```

On `translate`, the plugin fetches the translation and calls `ui.update`:

```json
{
  "point": "ui.message_accessory",
  "instance": "1312345678901234567",
  "tree": {
    "type": "column",
    "gap": 2,
    "padding": [4, 0],
    "children": [
      { "type": "text", "text": "God morgen, alle sammen", "markdown": true },
      {
        "type": "row",
        "gap": 6,
        "children": [
          { "type": "icon", "name": "Language", "size": 14, "color": "icon-muted" },
          { "type": "text", "text": "Translated from Norwegian", "size": "xs", "color": "text-muted" },
          { "type": "button", "label": "Hide", "variant": "secondary", "size": "xs", "on_click": "hide" }
        ]
      }
    ]
  }
}
```

The test plugin in [examples/plugins/ui_mounts](../../examples/plugins/ui_mounts) adds one thing at every point, written with the SDK's builders.
