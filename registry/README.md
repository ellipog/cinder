# cinder-registry

The server behind `cinder-core store`. It takes signed plugin sources, builds each one in a sandbox, lists them for the admin to review, and serves the index the admin signs and the WebAssembly modules and native libraries it names.

The admin key never goes on the server. The admin signs the index on their own machine with `cinder-core admin approve`, and clients check every index against the admin public key compiled into cinder-core (`ROOT_KEY` in `store.calx`) and the key rotations the server publishes.

## Build

```sh
make build/cinder-registry
make test-registry   # needs bwrap and prlimit
```

## Requirements

- Linux x86_64 with unprivileged user namespaces, so `bwrap` can make a sandbox without root.
- `bwrap` (bubblewrap) and `prlimit` (util-linux) in `/usr/bin`.
- libcurl, for GitHub imports.
- A calx install kept at a fixed version for builds, for example a copy of `~/.calx` in `/opt/cinder-registry/calx`. The whole install folder is bound read-only into each build, so keep nothing else in it.
- A copy of `sdk.calx` from the Cinder release the plugins are built for.
- For native plugins: a copy of `sdk_native.calx` and `native/*.calx` from the same release in one folder (`--native-sdk`), `clang`, `ar` and `pkg-config` in `/usr/bin`, and the development headers of every pkg-config package a native plugin's `[build]` names. The server builds native plugins for its own platform only, which must be linux-x86_64.

## Deploy

1. On the admin's own machine, make the admin key and note the public key it prints:

   ```sh
   cinder-core admin init
   ```

   The key goes in `~/.config/cinder/admin.key`, mode 0600. Back it up. `cinder-core admin init /other/path` puts it elsewhere and records the path as `[store] admin_key` in `native.toml`.

2. Set `ROOT_KEY` in `store.calx` to that public key and build cinder-core.

3. On the server, as root:

   ```sh
   useradd --system --home /var/lib/cinder-registry --shell /usr/sbin/nologin cinder-registry
   install -Dm755 build/cinder-registry /opt/cinder-registry/bin/cinder-registry
   cp -a ~/.calx /opt/cinder-registry/calx
   install -Dm644 sdk.calx /opt/cinder-registry/sdk.calx
   install -Dm644 sdk_native.calx /opt/cinder-registry/native-sdk/sdk_native.calx
   install -Dm644 -t /opt/cinder-registry/native-sdk/native native/*.calx
   install -d -o cinder-registry -g cinder-registry /mnt/storagebox/cinder-registry
   install -Dm644 registry/cinder-registry.service /etc/systemd/system/cinder-registry.service
   ```

   Replace `ROOT_PUBLIC_KEY` in the unit with the public key from step 1, then:

   ```sh
   systemctl daemon-reload
   systemctl enable --now cinder-registry
   journalctl -u cinder-registry -f
   ```

4. Put a TLS reverse proxy in front of `127.0.0.1:8080`. It must allow request bodies of 20 MiB and set `X-Forwarded-For`, since `--trust-proxy` takes the client address from its last entry for the rate limits. Without a proxy, leave out `--trust-proxy`.

5. Point clients at it in `~/.config/cinder/native.toml`:

   ```toml
   [store]
   url = "https://plugins.example.org"
   ```

## Options

| Option | Is |
| --- | --- |
| `--listen ADDR:PORT` | Where to listen. Default `127.0.0.1:8080` |
| `--db PATH` | The SQLite database of submissions, owners and nonces. Keep it on a local disk |
| `--data DIR` | The key chain, the signed index and the stored sources and modules. Every write is atomic, so this can be a mounted storage box |
| `--calx PATH` | The calx binary, inside its install's `bin` folder |
| `--sdk PATH` | The `sdk.calx` builds get |
| `--native-sdk DIR` | A folder holding `sdk_native.calx` and `native/`, which native builds get. Without it the server refuses native plugins |
| `--root PUBKEY` | The admin public key the key chain starts at |
| `--trust-proxy` | Take the client address from `X-Forwarded-For` |
| `--work DIR` | Where builds run. Default a new folder in the system's temporary folder |
| `--codeload URL` | A stand-in for `https://codeload.github.com`, for tests |
| `--allow-uploads` | Take source archives (`POST /v1/submit`) as well as GitHub imports. Their source isn't public, and the review says so. cinder.moe runs without it |

The server logs one line per request to standard error: time, client address, method, target, status and body size. SIGTERM or SIGINT stops it after killing a running build.

## Data

```
DIR/keys.json            the root key and every rotation, signed by the key before it
DIR/index.json           the index, exactly as the admin signed it
DIR/index.sig            its Ed25519 signature, base64
DIR/sources/SHA256.tar   each submitted source archive
DIR/builds/SHA256.wasm   each successful build, with its custom sections stripped
DIR/builds/SHA256.so     each successful native build
DIR/files/SHA256.wasm    the modules the index names, served to clients
DIR/files/SHA256.so      the native libraries the index names, served to clients
DIR/files/SHA256.tar     the sources the index names, served to anyone
```

Back up `DIR` and the database together.

## Builds

Each submission builds alone, one at a time, with `calx build --target wasm32 plugin.calx` inside bubblewrap: no network, a new user, PID, IPC and UTS namespace, `/usr` and the calx install read-only, the source read-only, a 256 MiB tmpfs as the work folder, and `prlimit` limits of 120 s of CPU, 4 GiB of address space and 16 MiB per file. The server kills a build after 120 s of wall time. It keeps the first 64 KiB of the build log. A failed build stays pending with its log until the admin rejects it.

The module's custom sections hold a temporary file name that changes on every build, so the server strips them. The same source and calx then give the same bytes, which is what the index's `wasm_sha256` names.

An ABI 3 plugin builds the same way, from the `plugin.calx` in the folder its `module` line names (`module examples.plugins.translate.plugin` puts the source in `examples/plugins/translate/`), with a 16 MiB limit on the module.

A native plugin (`trust = "native"`) builds for the server's platform, linux-x86_64, in the same sandbox, with 64 MiB per file and `sdk_native.calx` and `native/` from `--native-sdk` bound read-only. A script, which the build log echoes, compiles each file `[build] c` names with `clang -std=c11 -O2 -fPIC -Wall` and the `pkg-config --cflags` of the packages `[build] pkg_config` names, archives them as `lib<link>.a`, and runs `calx build --cdylib --release --cpu x86-64 -L` on that folder. Only compile flags come from pkg-config, so the C code opens the libraries it calls at run time with `dlopen`. The library must be an ELF file of at most 16 MiB.

## Limits

- A source archive is a plain tar of at most 10 MiB and 64 files: `plugin.toml`, `.calx` files, `.md` and `.txt` files, `LICENSE` and `COPYING`, and the images `README.md` shows, at relative paths without `..`, and no links. Its files other than images are at most 1 MiB together. A native plugin's may hold `.c` and `.h` files too. The server provides `sdk.calx` and `sdk_native.calx`.
- `README.md` and its images keep to the limits in [docs/plugins/README.md](../docs/plugins/README.md#readme), and each image is a PNG, JPEG, GIF or WebP file by its first bytes. A submission over one gets 400.
- A native plugin is taken only when the store's current admin key signs the submission or import (`X-Cinder-Author` is that key). Others get 403.
- An import is taken only at a full 40-character commit SHA, never a branch or tag. Imports from github.com/ellipog/cinder are taken only from an admin key.
- Only an admin key may submit or import the names of Cinder's own plugins (`OFFICIAL_NAMES` in `protocol.calx`) or names that read the same, or a name, title or author that reads as "Cinder". A name that reads the same as another author key's is refused too. Others get 403 ([docs/security.md](../docs/security.md#reserved-names)).
- 20 submissions an hour from one address, 10 an hour from one author key, 60 submit or import attempts an hour from one address, 5 submissions waiting for review per author key and 200 in all.
- A GitHub archive is at most 16 MiB, 32 MiB unpacked, and is fetched in 30 s. Four imports run at once at most.
- Signed requests must be within 5 minutes of the server's clock. Admin request nonces are kept for 10 minutes.

## HTTP

| Request | Does |
| --- | --- |
| `GET /v1/keys` | The key chain, JSON |
| `GET /v1/index.json`, `GET /v1/index.sig` | The index and its signature. 404 until the first approval |
| `GET /v1/files/SHA256.wasm`, `GET /v1/files/SHA256.so` | A module or native library the index names, cached for a year |
| `GET /v1/files/SHA256.md`, `.png`, `.jpg`, `.gif`, `.webp` | A README or README image the index names, cached for a year. The server takes them from the approved source when it starts and when an index is published |
| `GET /v1/files/SHA256.tar` | A source the index names, as the store built it |
| `POST /v1/submit` | A source tar, with `X-Cinder-Author` (public key), `X-Cinder-Time` (Unix seconds) and `X-Cinder-Signature` over `cinder-submit-v1\nNAME\nVERSION\nSHA256\nTIME`. 202 with `{id, name, version, status}`. 403 without `--allow-uploads` |
| `POST /v1/import` | `{repo, git_ref, path, author, time, sig}`, with `sig` over `cinder-import-v1\nREPO\nREF\nPATH\nTIME`. `git_ref` is a commit SHA. The server fetches `https://codeload.github.com/REPO/tar.gz/REF`, takes the folder `path`, and records the repository, commit and folder with the submission. 202 as for a submit |
| `POST /v1/review` | `{index, sig}`: a new index signed by the current admin key. Its seq must be higher, and each new or changed entry must match a built submission by the name's owner. Without `--allow-uploads`, a new version must come from a repository. An entry that only gains `repository`, `commit` and `path` is the admin recording where an older plugin came from (`cinder admin origin`) |
| `POST /v1/keys` | `{old, new, seq, sig, index, index_sig}`: a rotation signed by the current key, with the index signed again by the new key at a higher seq |
| `GET /v1/pending` | Submissions waiting for review, JSON, with each one's `abi`, `trust`, `platform`, `hosts` and, for ABI 3, `manifest`. Admin-signed |
| `GET /v1/submissions/ID/source` | The source tar. Admin-signed |
| `GET /v1/submissions/ID/log` | The build log. Admin-signed |
| `POST /v1/submissions/ID/reject` | `{reason}`. Admin-signed |
| `GET /p/NAME` | The share page for an approved plugin: its tile, title, authors, version, description and how to get Cinder, with Open Graph tags for link previews. A plain 404 page for a name the index doesn't have. Caddy sends `https://cinder.moe/p/*` here |
| `GET /p/NAME.png` | The plugin's tile as a 256 px PNG, for the preview |

An admin-signed request has `X-Cinder-Time`, `X-Cinder-Nonce` (16 to 64 letters, digits, `-` or `_`) and `X-Cinder-Signature` over `cinder-admin-v1\nMETHOD\nPATH\nTIME\nNONCE`. Errors are `{"error": "..."}`.

The first author key to submit a name owns it. If the name was never approved, it's released when its owner's last waiting submission is rejected. A native plugin stays the admin's after a key rotation: the new admin key may publish its updates.

## Index

`index.json` holds `seq`, `generated` (Unix seconds), `plugins` and `hosted`. Menu plugins (ABI 2) are in `plugins`, each with `name`, `version`, `description`, `authors`, `author_key`, `permissions`, `menus`, `wasm_sha256`, `wasm_size`, `source_sha256`, `approved_at`, `repository`, `commit` and `path`. ABI 3 plugins are in `hosted`, which clients from before ABI 3 pass over:

```json
{
  "name": "media_codecs",
  "version": "1.0.0",
  "author_key": "admin public key",
  "manifest": "the source's plugin.toml",
  "builds": [{"platform": "linux-x86_64", "sha256": "...", "size": 321456}],
  "source_sha256": "...",
  "approved_at": 1797465600,
  "repository": "https://github.com/ellipog/cinder",
  "commit": "8475ef033fbe2fe7fae237cb9abe2f0b47862e99",
  "path": "plugins/media_codecs"
}
```

`repository`, `commit` and `path` say where the source is public: a GitHub repository, a full commit and the plugin's folder in it. They're empty for an uploaded plugin, and older clients pass over them. A plugin is Official when its repository is github.com/ellipog/cinder and its `author_key` is an admin key.

A WebAssembly plugin has one build, for `wasm32`. A native one has one for each platform it was built for; clients on other platforms list it as not offered and won't install it. Clients take a native entry only when its `author_key` is the root key or a key the chain rotated to, and check each download's size and SHA-256 against its build. The client installs `manifest` as `NAME.toml` next to `NAME.wasm` or `NAME.so`.

An entry whose source has a `README.md` also has `readme`: `{"sha256", "size", "media": [{"path", "sha256", "size"}]}`, `media` being the images it shows at their paths next to it. Clients fetch them from `/v1/files/` with the extension of their path (`.md` for the README, `.jpg` for `.jpeg`), check each size and SHA-256, and keep them in `NAME.readme/` when they install the plugin. Older clients pass over `readme`.
