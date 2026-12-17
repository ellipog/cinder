# ABI 1 and 2

Accent plugins (ABI 1) and menu plugins (ABI 2) were Cinder's first plugin kinds, and they still work. They don't use the bus: each call runs in a worker process, a fresh WebAssembly instance per call. New plugins use ABI 3 ([host.md](host.md)), but the store takes only ABI 2 plugins so far.

## Files and switches

A plugin is `Name.wasm` and `Name.toml` in the `plugins` folder of Cinder's config directory: `~/.config/cinder/`, `$XDG_CONFIG_HOME/cinder/`, or `$CINDER_CONFIG` when it's an absolute path. Names start with a letter or digit and can contain up to 32 ASCII letters, digits, underscores or hyphens. `Cinder` is reserved.

Menu plugins are switched in the `[plugins]` table of `native.toml` in Cinder's config directory. Discord picks up new menu plugins when it starts.

```toml
[plugins]
Name = true
```

Accent plugins are switched in the `accents` array of `settings.toml`. You can also edit it directly. Set `accents = []` to disable all accent plugins. Up to 12 can be active at once. The built-in Cinder accent returns black for light backgrounds and white for dark ones.

```toml
accents = ["Cinder", "Name"]
```

`cinder --enable` and `--disable` switch both kinds. `--enable` runs the plugin before saving: an accent plugin for both simulated appearances, a menu plugin once for each export with test IDs. `--disable` turns a plugin off without loading it, even if its files are gone. Switches follow the name, so replacing a plugin under the same name keeps it enabled.

`cinder --plugins` runs the accent plugins and prints JSON with `accents` and `failures`. A broken plugin does not stop the others from running. The command exits nonzero if any failed. No live Discord appearance data goes to WASM.

Each plugin call runs in a worker process with two seconds and 512 MiB of virtual address space, including compilation. The module gets no imports, so it can't reach the network or Discord's data. A menu plugin gets only the IDs of what was clicked.

## ABI 1

Export `cinder_v1_accent` with signature `(i32) -> i32` in WebAssembly or `int32_t cinder_v1_accent(int32_t appearance)` with the native C ABI. The input is light (`0`) or dark (`1`). Return an RGB integer from `0x000000` to `0xFFFFFF`. Calx native builds use `--cdylib`; the runner calls `calx_init` and `calx_shutdown` around the entry point.

The manifest must specify `abi = 1` and `permissions = ["appearance.read"]`. The caller grants one simulated appearance. A manifest cannot opt into native execution or change the budgets.

The [Cinder accent example](../../examples/cinder_accent.calx) uses the [Calx SDK](../../sdk.calx). Both builds read the same [manifest](../../examples/cinder_accent.toml). From the repository root:

```sh
make demo          # WebAssembly, dark appearance: #FFFFFF
make demo-native   # trusted local example, light appearance: #000000
calx run -L build -L build/wasmtime-v48.0.11-x86_64-linux-c-api/lib runner.calx -- examples/cinder_accent.toml build/cinder_accent.wasm --grant-light
```

WebAssembly is the default. Each call gets a fresh store, no imports or WASI, one linear memory up to 16 MiB, and one table up to 4,096 elements. The start function and entry point share 100,000 fuel units. Modules are limited to 4 MiB and manifests to 16 KiB. Running the development runner directly skips the worker's process limits.

Native code runs with the runner's full privileges. It requires an absolute `.so` path and a final `--trust-native` argument. Never use this flag for untrusted plugins.

## ABI 2

The manifest specifies `abi = 2`, `permissions = []` and 1 to 8 menu items:

```toml
abi = 2
permissions = []

[[menu]]
target = "message"   # message, user, channel, server or composer
label = "Copy relative time"
export = "relative_time"
```

A label is 1 to 64 characters, without control characters or spaces at either end. An export is a C identifier of up to 48 characters. A target can't list the same label or export twice. Other keys are errors.

Clicking a context menu item copies the text the plugin returns. `composer` items go in the menu of a Cinder button in the message box, which shows only while a plugin with composer items is on. Clicking one inserts the text at the caret, with spaces and line breaks at either end removed.

The module exports its linear memory as `memory` and each export as a function `(id: i64, extra: i64) -> i64`. `id` is the message, user, channel or server ID, or for composer items the ID of the channel being typed in. `extra` is the channel ID for message items and 0 for the others. The function returns `(address << 32) | length` of UTF-8 text in its memory, at most 4,096 bytes, or a negative number on failure. `reply` in the [Calx SDK](../../sdk.calx) does this, as in the [relative time example](../../examples/relative_time.calx).

Each call gets a fresh WebAssembly instance with the same limits as ABI 1, except for 1,000,000 fuel units, since building text costs a Calx plugin about 35 units a byte. Only WebAssembly is supported.

When an item is clicked, Cinder runs:

```sh
cinder action NAME EXPORT ID EXTRA
```

It checks that `NAME` is an enabled menu plugin that declares `EXPORT`, runs the export in a worker, and prints exactly the text it returned. On failure it prints a reason to standard error and exits with 2 for invalid arguments, 3 when it won't run the plugin, or 4 when the plugin fails.

From the repository root:

```sh
make build/relative_time.wasm
calx run -L build -L build/wasmtime-v48.0.11-x86_64-linux-c-api/lib runner.calx -- --action examples/relative_time.toml build/relative_time.wasm relative_time 1593540240998400005 0
```

`make test-plugins` tests manifests, the runner and `cinder action`. `make test` includes it.
