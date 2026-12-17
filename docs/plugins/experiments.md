# Experiments

Plugins can list the experiments Discord knows, with what Discord assigned and what is overridden, and hold an experiment at a treatment or clear its override. Overrides go through Phoenix's own developer-override op and stay on this computer. People use the same thing on the Experiments page in Cinder's settings. How it works inside Phoenix: [docs/internals/experiments.md](../internals/experiments.md).

| Name | Kind | Status |
| --- | --- | --- |
| `experiments.list` | capability | Unit-tested. Not checked in Discord yet |
| `experiments.set` | capability | Unit-tested. Not checked in Discord yet |
| `experiments.changed` | point | Unit-tested. Not checked in Discord yet |

## Permissions

| Permission | Shown to people | Risk |
| --- | --- | --- |
| `experiments.override` | See Discord's experiments and turn them on or off on this computer | High |

An override can turn on features Discord hasn't finished, and some of them can break Discord until the override is cleared, so it is High. All three names need it.

## An experiment

`experiments.list` gives a list of these:

```json
{
  "id": "2026-06-some-feature",
  "hash": 2598928593,
  "title": "Some feature",
  "description": "",
  "kind": "user",
  "known": true,
  "assigned": 0,
  "override": 1,
  "effective": 1,
  "on": true,
  "treatments": [
    {"id": 0, "name": "Control", "label": ""},
    {"id": 1, "name": "Treatment 1", "label": ""}
  ],
  "servers": [],
  "rollout": "",
  "applies": "restart"
}
```

| Member | Meaning |
| --- | --- |
| `id` | The experiment's name, or `null` when Discord gave only its hash |
| `hash` | MurmurHash3 of the name. Always there |
| `title` | A title for people: Discord's, one made from the name, or the hash |
| `description` | Discord's description, often empty |
| `kind` | `"user"` or `"server"` |
| `known` | Whether this Discord has a definition for it. Only known experiments can be overridden |
| `assigned` | The treatment Discord assigned. For a server experiment, the one most of the servers it is on in have, or Control (0) when it is on in none |
| `override` | The treatment it is held at, or `null` |
| `effective` | `override` when set, else `assigned` |
| `on` | Whether `effective` isn't Control (0) |
| `treatments` | Each treatment's id, name (`Control`, `Treatment N`) and Discord's label |
| `servers` | For a server experiment, the names of your servers it is on in |
| `rollout` | For a server experiment, its rollout in words |
| `applies` | `"now"` or `"restart"`. Every override is `"restart"` for now, since Discord doesn't say which features read an experiment only at start |

The list is read from Discord's cache at most once a minute.

## Capabilities

| Capability | Takes | Answers |
| --- | --- | --- |
| `experiments.list` | `{"query": "", "show": "all", "kind": "both"}`, each optional | The experiments that match, as above |
| `experiments.set` | `{"id": "2026-06-some-feature", "treatment": 1}` | `{}` once Discord has made the change |

`experiments.list`:

- `query` matches the title, name, hash, description, and treatment names and labels, ignoring case.
- `show` is `"all"`, `"on"` or `"overridden"`.
- `kind` is `"both"`, `"user"` or `"server"`.

`experiments.set`:

- `id` is the experiment's name, or its hash as text.
- `treatment` is one of its treatment ids, or `null` to clear the override so Discord's assignment counts again.
- It waits up to 3 seconds for Discord's main thread to make the change.

Errors: `no experiment <id>`, `<id> has no treatment <n>`, `Discord has no definition for <id>, so an override would change nothing`, `Discord gave this experiment no name, so it can't be overridden`, `Discord hasn't loaded its experiments yet`, `Discord's main thread isn't reachable yet; try again once Discord has finished starting`, `Discord didn't answer in time`, `overrides are off: <why>`.

Cinder logs every change a plugin asks for, with the plugin's name.

## Points

| Point | Data | When |
| --- | --- | --- |
| `experiments.changed` | `{"id": "2026-06-some-feature", "override": 1}` | After an override is set (`override` is the treatment) or cleared (`null`), from the page or a plugin |

## What isn't offered

- Overrides for experiments Discord gave only a hash for. Phoenix's op takes a name.
- Names and descriptions Discord doesn't ship. See [Names and descriptions](../internals/experiments.md#names-and-descriptions).
- Restarting Discord. The page has a button for it; plugins can't do it.
