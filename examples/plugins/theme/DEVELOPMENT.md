# Install Tide

| File | Has |
| --- | --- |
| `Tide.toml` | The manifest. A theme needs `abi = 3` and the `theme.change` permission |
| `Tide/theme.toml` | The colours and fonts |

The fonts aren't in the repository. Get Roboto and Roboto Mono (Apache License 2.0) from Google Fonts, and put `Roboto-Regular.ttf`, `Roboto-Bold.ttf` and `RobotoMono-Regular.ttf` in `Tide/`. Without them Tide still changes the colours, and Discord keeps its own fonts unless Roboto is installed on the system.

To try it, copy `Tide.toml` and `Tide/` into Cinder's plugins folder (`~/.config/cinder/plugins` on Linux) and turn Tide on in the Plugins page.
