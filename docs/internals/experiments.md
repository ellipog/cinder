# Experiments

How Phoenix keeps its experiments, how Cinder reads and overrides them, and what Discord's own staff Experiments page does. The code is in `native/experiments*.calx` and `native/experiments_rt.c`. Plugins use it through the bus ([docs/plugins/experiments.md](../plugins/experiments.md)).

Addresses below are for Phoenix build `e1e97e733f12496139c453c9003739af10b7ee64`. The locators find them again in other builds, and the plan's `[experiments]` table holds them. To look up the Discord source files named here, run `make atlas` and search `docs/plugins/atlas/` with `rg`.

## What Discord assigned

Phoenix keeps the assignments it got from Discord in the account's cache, `cache.sqlite` in the data dir. The `meta` table's row `k = 'experiments'` is one JSON object:

| Member | Holds | Cinder reads |
| --- | --- | --- |
| `user` | Legacy user experiments, by hash: `bucket` and `revision` | `bucket`, the assigned treatment |
| `guild` | Legacy server experiments, by hash: the rollout rule | `hash_key`, `overrides`, `overrides_formatted`, `populations` |
| `apex` | Apex user experiments, by hash | `variant` |
| `apex_guild` | Apex server experiments, by server id, then by hash | `variant` for each server |

Every key is the experiment's hash: MurmurHash3 x86 32-bit of its name, seed 0.

A legacy server experiment's rule gives each server a bucket:

1. `overrides`: bucket to server ids, checked first.
2. A position: murmur3 of `"<hash_key>:<server id>"` modulo 10000. `hash_key` is the experiment's name when it is null.
3. `overrides_formatted`, then `populations`: each population has ranges of positions per bucket and filters. A server gets the first bucket whose population's filters it passes and whose range holds its position.

Cinder checks the filters it can: id range, member count range, server features and server ids. It doesn't count a server in when a filter is of another kind. Bucket -1 or 0 means the server isn't in the experiment. The servers come from the cache's `guilds` table (id, name, features, member count only).

## What Phoenix knows

Phoenix carries static definitions in its binary. The locators find them (`experiments_locate.calx`) and the plan lists their addresses:

- **Legacy** (`legacy` in the plan, 40 in this build, 24 distinct): a name such as `2025-12_some_feature`, a title, a list of (label, treatment id), the client source file, and flags. The flags' low byte is 2 for a server experiment.
- **Apex** (`apex`, 655 in this build, 423 distinct): a name such as `2026-06-some-feature`, a list of variant ids, and the name's hash. Most leave the hash out (0); the locator takes those when their variants look like variant ids. No title, description or labels.

The same experiment can be defined more than once, each time with some of its variants. Cinder merges them. It reads them from Phoenix's memory at start-up. An apex name becomes a title (`2026-06-some-feature` is "Some feature"). A legacy experiment's description is its one treatment label when that says more than the title.

## Names and descriptions

An account's cache assigns more experiments than Phoenix defines. One account's cache held 363 experiments (3 legacy user, 17 legacy server, 342 apex user and 12 apex server rows; some hashes are in two kinds). Of those:

- 155 have a definition, so the page names them and can override them;
- 27 more match a name somewhere in Phoenix's binary that isn't in a definition the locators find;
- 181 match no string in Phoenix's binary at all.

The page lists the last two groups at the end, under "No name from Discord", by hash, and doesn't let them be overridden: the override op takes a name, and without a definition nothing in Phoenix is known to read them.

None of the definitions have descriptions. Only legacy ones have titles and treatment labels.

Sources for the missing names and descriptions, none of them used:

| Source | Gives | Cost |
| --- | --- | --- |
| Discord's staff metadata fetch (below) | Probably names and descriptions | May be a staff-only route. Never call it |
| A community-run experiment tracker, at run time | Names, often descriptions and treatment labels, for most hashes | A runtime dependency on a third-party service, and the tracker sees the user's IP address. The user's call |
| A snapshot of such a dataset, built into Cinder | The same, without the runtime dependency | Goes stale with each Discord build, and needs the dataset's license to allow it |
| A names file on Cinder's own registry (the plugin store's server) | Whatever the user curates | Someone has to keep it up to date |

## Overrides

### The op

Phoenix's settings change an override through an op in its client crate (`developer_overrides.rs`). The plan's `set_override` is a small wrapper Phoenix's settings call (`0x16491b10`):

```
set_override(client: &Arc<Inner>, name_ptr, name_len, tag: u32, variant: u32)
```

`tag` 1 holds the experiment at `variant`; `tag` 0 clears its override. The handler then:

1. Reports a set override to Discord's analytics (the call at `analytics_call`, `0x16491bb5`, to `analytics`, `0x165f11f0`).
2. Updates the overrides map through the reducer.
3. Saves the pref.
4. Calls the function that re-applies experiments with the client (`changed`, `0x163ef4c0`), which tells Phoenix's views.

Cinder never runs the op with step 1 in place. At start-up it checks that the 5 bytes at `analytics_call` are a `call rel32` to `analytics`, and replaces them with a 5-byte nop. If the bytes don't match, overrides stay off and the page says why.

Cinder gets the client from two hooks with the role `experiments_client`, whose first argument is the client:

- `experiments.dispatch` (`dispatch`, `0x16466900`), Phoenix's dispatcher. Every action and gateway event goes through it as `dispatch(client, action, ..)`, from start-up on. The locator finds the handler for the events that change experiments (`0x163efa90`, the function that both calls and tail-jumps to `changed`), then takes the largest function that calls that handler.
- `experiments.client` on `changed` itself. Phoenix only calls `changed` after experiments change, not at start, so on its own this hook left overrides off until Discord changed one itself (seen on 2.0.101652). Hooking `0x163efa90` alone (plan 26) didn't help either: it only runs for those few events.

The op runs on Discord's main thread only, from the page's handlers or from a `CALL` job (`native/dispatch.calx`) for plugins.

### Where they are kept

Phoenix keeps the overrides in the pref `libdiscord.experiment_overrides`. Its value is a JSON string holding `ldxo1:` and URL-safe base64 of:

- 4 bytes: murmur3 of the JSON text, seed `0x0b5c0e01`, as a check;
- the JSON text, an object of name to treatment,

XORed 4 bytes at a time with an xorshift32 stream. Phoenix ignores a value whose check fails, so a hand-edited pref does nothing. Cinder only reads it (`decode_overrides`), and only changes overrides through the op.

Not yet verified: whether the pref is in `device_prefs.json` or the cache's `prefs` table. Cinder reads both. Cinder never writes either file. In the test harness, `device_prefs.json` must not be touched at all.

### Clearing

Clearing an override (tag 0) removes it from the map, so Discord's assignment counts again. Choosing the assigned treatment on the page clears the override rather than holding it there.

### Live or after a restart

The op applies an override at once and tells Phoenix's views. A feature that read the experiment when Discord started keeps that value until a restart, and Phoenix's definitions don't say which features do. Cinder shows every override as applying after a restart, which is never wrong. Restart Discord waits up to 3 seconds for the pref on disk to match, runs the installed Cinder's `cinder launch --after <pid>` (`{data}/current/cinder`, so the newest release after an update), and sends Discord SIGTERM. Outside an installed release, such as a dev build, it asks the user to close and reopen Discord instead.

## The staff gate

Discord's settings sidebar has a staff-only section, which Discord hides for everyone else. Its first page is the Experiments page, the next one the page Cinder's Plugins page takes. Cinder's sidebar hook (`page_visible`) shows only Cinder's own pages. Cinder doesn't call, patch or read the staff gates (`ops/experiments/staff_gates.rs`), and doesn't change the user's flags.

The staff list op (`ops/experiments/staff_list.rs`) checks a staff gate first. Which flag each gate reads isn't traced.

## Discord's staff Experiments page

Discord's DevTools crate draws the staff page (`nav/settings/experiments.rs`). On render it:

- calls the staff list op, at `0xebce4e2`, for every experiment with its assignment and override;
- spawns a metadata fetch, at `0xed284c0`, for names and descriptions. Whether this calls a staff-only HTTP route isn't verified, so Cinder treats it as one;
- sets and clears overrides through the same wrapper Cinder uses, at `0xebce42c`;
- has a search field built on mana's `FieldState`, at `0xed7dbbc`.

Cinder never draws this page. `settings_page` in `native/inject.calx` draws Cinder's page in its place, and `page_visible` hides the Experiments item when Cinder can't draw its page.

## Not verified yet

These need a live run:

- that the override stays local: the pref holds it and no request carries it;
- where the pref is stored;
- that the client capture works and the op succeeds;
- which overrides show without a restart;
- the restart flow.
