# Theme

Plugins can change Discord's colours and fonts. A theme plugin is a folder of colours and fonts that people switch on and off on the Plugins page. Any plugin with the `theme.change` permission can also set colours and fonts while it runs.

| Name | Kind | Status |
| --- | --- | --- |
| Theme plugins (`theme.toml`) | plugin kind | Built and unit tested. Not yet checked in a running Discord |
| `theme.set` | capability | Built and unit tested. Not yet checked in a running Discord |
| `theme.get` | capability | Built and unit tested. Not yet checked in a running Discord |
| `theme.changed` | point | Built. Not yet checked in a running Discord |
| Per-view colours | through the views area | Built and unit tested. Not yet checked in a running Discord |
| Discord's own theme switch as a point | point | Planned |
| High contrast colours, shadows, text sizes | | Planned |
| Spacing and corner radius | | Not theme data; see [below](#spacing-radius-and-shadows) |

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `theme.change` | Change Discord's colors and fonts | Low |
| `theme.read` | See Discord's theme colors and fonts | Low |

## How Phoenix draws its theme

### Themes

Phoenix builds four themes from a JSON file inside it, once, the first time anything asks for a colour:

| Id | Mode |
| --- | --- |
| `dark` | dark |
| `light` | light |
| `midnight` | dark |
| `darker` | dark |

Each theme has an id, a mode, about 750 colour tokens, 16 shadows, and about 200 high contrast colours that Discord uses when its high contrast setting is on. The user's Appearance setting picks the theme.

### Colour tokens

A token is a named colour, such as `background-base-low` (the main background), `text-default` or `background-brand` (the accent, blurple in Discord's own themes). Every theme has the same tokens. They come in families by their first word: `control` (105), `text` (43), `badge` (43), `background` (32), `chart` (28), `icon` (23), `chip` (22), `ansi` (16), `interactive` (15), `chat` (14) and more.

`theme.get` lists every token with its colour in each theme. Discord adds and renames tokens between versions, so a theme that names one this Discord lacks still works: that colour is skipped and the log says so.

To find the token that paints something, look its colour up in `theme.get`'s answer, or `theme.set` a likely token to a loud colour and look.

### Fonts

| Family | Used for | Theme key |
| --- | --- | --- |
| gg sans | Text | `text` |
| gg sans mono | Code blocks | `mono` |
| ABC Ginto Nord, ABC Ginto Discord Nord | Headings and display text | `display` |

Text sizes are a fixed table of 38 styles, each with a size, line height, letter spacing, weight and one of these families. For example `body-md` is 16 px on 20 px at weight 400, `heading-xl` 24 on 32 at 600, `display-lg` 44 on 44 at 700, and `mono-md` 12 on 16. A theme changes the families, not the sizes.

### Spacing, radius and shadows

Spacing and corner radius aren't theme data: each view's code sets them as numbers when it builds its elements. A theme can't change them everywhere at once. Changing them for one view belongs to the views area's style overrides ([views.md](views.md)).

Shadows are theme data: `elevation-*` and `shadow-*`, each a list of layers with x, y, blur, spread and an HSLA colour. Cinder doesn't change them yet.

### Where GPUI reads them, and how a change spreads

- **Colours.** Views read the token colours of their window's theme every time they render, from the themes Phoenix built at start. Cinder keeps Discord's original colours, writes the mix of every active layer over them, then asks GPUI's main thread to refresh every open window. Each window draws with the new colours on its next frame. Turning a theme off writes Discord's own colours back, exactly.
- **Fonts.** GPUI looks each font up by family when it lays out text, and keeps what it found. Cinder gives the theme's font files to GPUI's text system before the first lookup after a change, then answers lookups for Discord's families with the theme's. GPUI resolves a text run's font each time it draws it, so the refresh switches fonts too.
- **Discord's own theme switch.** When the user picks another theme in Appearance, Phoenix draws the window from the same themes, so the layers stay on.

## Theme plugins

A theme plugin is a manifest and a folder in Cinder's plugins folder. It has no code:

```
plugins/
  Tide.toml
  Tide/
    theme.toml
    Roboto-Regular.ttf
    Roboto-Bold.ttf
    RobotoMono-Regular.ttf
```

`Tide.toml`:

```toml
name = "Tide"
version = "1.0.0"
description = "Teal accent, green-gray backgrounds and Roboto"
authors = ["Cinder"]
abi = 3
permissions = ["theme.change"]
```

`Tide/theme.toml`:

```toml
# Every theme.
[colors]
background-brand = "#14a38b"
text-brand = "background-brand"   # a token name copies that token's colour

# Every dark theme: dark, midnight and darker.
[dark]
background-base-low = "#1a2624"

[light]
background-base-low = "#f4f8f7"

# One theme, by id.
[midnight]
background-base-lowest = "#000000"

[fonts]
text = "Roboto"
mono = "Roboto Mono"
display = "Roboto"
files = ["Roboto-Regular.ttf", "Roboto-Bold.ttf", "RobotoMono-Regular.ttf"]
```

[examples/plugins/theme](../../examples/plugins/theme) is a whole theme.

- **Colours** are `#rgb`, `#rgba`, `#rrggbb` or `#rrggbbaa`. A token name instead copies that token's colour once every colour is in place, so borders can follow the accent.
- **Order.** In one theme, `[colors]` goes first, then the mode's table, then the theme's own. Theme plugins apply in name order, then `theme.set` layers in the order they were set. Later wins.
- **Fonts.** The last layer that names a family wins. `files` are `.ttf`, `.otf` or `.ttc` files in the plugin's folder, up to 8 of 16 MB each, given to Discord before it looks the families up. A family can also be one installed on the system. If Discord can't find a family, its own font stays and the log says so. Bold and italic text need their own files.
- **Showing one theme.** `show = "light"`, at the top of `theme.toml` before any table, draws every theme with that theme's colours, on this computer only, whatever the account picked in Appearance. That theme's own tables apply, so `[light]` is what shows. The last layer with `show` wins. Only colours change: shadows and anything Discord picks by the theme's mode stay those of the account's theme. Discord syncs Appearance to the account, so this is the way to try a theme in light without changing it.
- **Limits.** 4096 colours per theme and 32 theme plugins.
- **Switching.** The Plugins page lists theme plugins with a switch. A switch applies at once, in every open window.
- **Installing.** Copy the manifest and the folder into the plugins folder. The store can't publish theme plugins yet.

## Capabilities

### `theme.set`

Permission `theme.change`. Puts your plugin's colours and fonts over Discord's and the theme plugins'. It takes the same shape as `theme.toml`, as JSON, `show` included, without `files`: use a font that's installed or that a theme plugin loads.

Each call replaces what your plugin set before. `{}` or `null` takes it away. It also goes when the user switches your plugin off.

```json
{
  "colors": { "background-brand": "#e0457b" },
  "dark": { "background-base-low": "#1b1418" },
  "fonts": { "text": "Inter" }
}
```

Answer:

```json
{ "applied": true, "problems": ["MyPlugin: no token background-brnad in this Discord"] }
```

`applied` is false when Discord hasn't built its themes yet. Your colours are kept and go on when it does. `problems` lists what of yours this Discord doesn't have, such as a token or a `show` theme. A colour that isn't one fails the call and leaves your colours as they were.

```calx
import sdk.{call}

fn accent() ! String {
    _ = try call("theme.set", ##"{"colors": {"background-brand": "#e0457b"}}"##)
}
```

### `theme.get`

Permission `theme.read`. The colours in use now, with every layer applied, and the fonts. `{}` gives every theme, `{"theme": "dark"}` one.

```json
{
  "themes": [
    { "id": "dark", "mode": "dark", "colors": { "background-brand": "#14a38bff", "text-default": "#ffffffff" } }
  ],
  "fonts": { "text": "Roboto", "mono": "Roboto Mono", "display": "Roboto" }
}
```

`colors` has every token. Colours are always `#rrggbbaa`.

## Points

### `theme.changed`

Permission `theme.read`. The colours or fonts changed: a theme plugin was switched, or a plugin called `theme.set` or was switched off.

```json
{ "plugin": "Tide", "reason": "plugin" }
{ "plugin": "MyPlugin", "reason": "set" }
```

Call `theme.get` for the colours. Discord's own theme switch in Appearance doesn't send it yet.

## Per-view colours

For the views area, not plugins directly. `native/theme.calx` has:

```calx
pub fn begin_view_colors(colors: List<(String, u32)>) -> List<(u64, u32, u32)>
pub fn end_view_colors(saved: List<(u64, u32, u32)>)
```

Call `begin_view_colors` on GPUI's main thread right before a view renders, with (token, `0xRRGGBBAA`) pairs, and `end_view_colors` with its answer right after. The elements that view's render builds get those colours. Child views render later and keep the theme.

Plugins reach it through the views area: `"colors": {"background-base-low": "#102030"}` in a view's props answer ([views.md](views.md)). The plugin needs `theme.change` as well as the view's own permission.

## Not done yet

- Checked with unit tests only, on themes laid out in memory as Phoenix lays them out. The check in a running Discord, in light and dark, is still to do.
- Linux x86-64 only. The locator reads ELF, and finding the window list uses `process_vm_readv`. Windows and macOS need their own locators.
- High contrast colours stay Discord's when its high contrast setting is on.
- Shadows and text sizes can't be changed.
- Discord's own theme switch isn't a point.
- The store can't publish theme plugins, and a plugin's `theme.set` colours stay after it stops on its own, until it's switched off or Discord restarts. Both need the plugin host.
