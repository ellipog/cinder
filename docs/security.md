# Security

How Cinder's plugin store makes sure that a plugin from it is what its admin reviewed, that its source is public, and that it never gets more access than the user agreed to. To report a vulnerability, see [SECURITY.md](../SECURITY.md).

## From source to install

1. **Public source at one commit.** The store at cinder.moe takes a plugin only from a public GitHub repository at a full 40-character commit SHA. A branch or tag could move after review, so the store refuses them. It fetches the folder from codeload.github.com itself and doesn't take uploads. A self-hosted store can take uploads with `--allow-uploads`, and the review then says the source isn't public.
2. **Sandboxed build.** The server builds each submission in bubblewrap: no network, the source read-only, and limits on CPU time, memory and file size ([registry/README.md](../registry/README.md#builds)).
3. **Review.** The admin reads the source and, for an update, a diff against the approved version. Before the diff, the review lists:
   - a new plugin;
   - native code;
   - each permission and host added or dropped;
   - a changed repository or folder;
   - a source that isn't public;
   - a name, title or author that passes for Cinder.
4. **Approval checks GitHub.** On the admin's own machine, `cinder admin approve` fetches the folder from GitHub at the commit again. It refuses unless that folder packs to the exact source (SHA-256) the server built. It then reads the name, version, permissions, trust, manifest and README from that source, and refuses if the server listed anything else, or a native plugin under a key that isn't the admin's. A server that showed one source and built another, or one manifest and listed another, is caught before anything is signed.
5. **Signed index.** The admin key signs the index on the admin's machine. The key never goes on the server. For each plugin, the index records:
   - the repository, commit and folder;
   - the SHA-256 of the source and of each build;
   - the approval time.
6. **Clients check everything.** Cinder checks:
   - the index's signature, against the root key compiled into it and the key rotations the store publishes;
   - that the index isn't older than the one it cached;
   - each download's size and SHA-256, against the index.

   A native plugin is taken only from an admin key.
7. **Public afterwards.** The store serves every approved source by its hash, at `/v1/files/SOURCE_SHA256.tar`. The plugin's dialog, its share page and `cinder store list` link to the repository at the reviewed commit.

No request makes a plugin installable without the admin key's signature. The server answers 401 or 409 to:
- an index signed by another key;
- an index that names a module no build made;
- a key rotation not signed by the current key;
- an unsigned request for a pending submission.

Unapproved builds and sources aren't served. `make test-registry` tries each of these.

## What people see

| Marker | Means |
| --- | --- |
| Official | One of Cinder's own plugins: from github.com/ellipog/cinder, signed by the admin key |
| Reviewed | Approved by the store's admin from its source. The dialog shows the version, the approval date and a Source button that opens the repository at the reviewed commit |
| Not reviewed | Everything else: built with `cinder dev` or cinder-dev, put in the plugins folder by hand, changed since the store installed it, or taken out of the store |

The marker comes only from the signed index and from checking that the installed files still have the hashes the store wrote. Cinder shows it on:
- the Plugins page (each card and the plugin's dialog);
- the install card under a share link in chat;
- the share page at cinder.moe/p/NAME.

## Permissions and consent

Each permission has one plain line and a risk: low, medium or high ([plugins/README.md](plugins/README.md#permissions)).

- **Turning a plugin on.** A native plugin, or a plugin with a high-risk permission, asks before it turns on. This applies on the Plugins page, in the chat card and in `cinder --enable`.
- **Updates.** An update that adds a permission, a host or native code never installs on its own:
  - The Plugins page and the chat card list what it adds, with Update and Cancel.
  - `cinder store update` leaves it waiting.
  - `cinder store update NAME --accept` takes it.

## Reserved names

Only the admin key can publish:
- the names of Cinder's own plugins (`OFFICIAL_NAMES` in [registry/protocol.calx](../registry/protocol.calx)), and names that read the same in another case or with `-` and `_`;
- a name, title or author that reads as "Cinder", including when it's spaced out, accented, or spelled with look-alike letters or digits;
- anything from github.com/ellipog/cinder.

The store also refuses a name that reads the same as one another author key already has.

## Publishing a plugin

1. Push the plugin's folder to a public GitHub repository.
2. Run `cinder publish` in the folder. In a checkout, it takes the folder as GitHub has it at the commit checked out. It stops if a source file has changes that aren't committed, or if the commit isn't pushed. `cinder publish --github OWNER/REPO@COMMIT --path FOLDER` does the same from anywhere.
3. The admin reviews every version, and the plugin is in the store once it's approved. Native plugins come only from the admin.

## Keys

- **The admin key** lives only on the admin's machine, mode 0600. `cinder admin rotate` hands over to a new key. The old key signs each rotation, and clients follow the chain from the root key.
- **Author keys** sign submissions and imports. The first key to submit a name owns it.
- **An older plugin.** `cinder admin origin NAME OWNER/REPO@COMMIT --path FOLDER` records where a plugin approved before this rule came from. It does so only after checking that GitHub's copy is the very source the index names.

- **The release key** signs Cinder's own releases. It's apart from the admin key, mode 0600 on the admin's machine. `cinder admin release-key` makes it. Its public key is compiled into Cinder (`KEYS` in release.calx) and written in site/install.sh. A new key goes into `KEYS` beside the old one a release before it starts signing.

## Cinder's own releases

1. **Built.** A `v*` tag builds each system's file and `SHA256SUMS` on GitHub, published as a pre-release. Installs and updates download the latest release, which a pre-release isn't.
2. **Signed.** On the admin's machine, `cinder admin sign-release VERSION` downloads that tag's `SHA256SUMS`, prints it, and writes `SHA256SUMS.sig`: the version and the release key's signature of the version and the SHA-256 of `SHA256SUMS`. It prints the two `gh` commands that upload the signature and mark the release latest.
3. **Checked.** `cinder update` downloads `SHA256SUMS` and `SHA256SUMS.sig` and installs only when a key in `KEYS` signed them, the signed version isn't older than the running Cinder, and the download has the listed hash. The check for updates in Discord offers nothing otherwise. So a file swapped after signing, a release made by someone without the key, and an old release put back are all refused.
4. **First install.** site/install.sh makes the same signature check with `openssl` when OpenSSL 3 is there, and says so when it isn't.

## Limits

- Review is done by a person. A reviewed plugin can still have bugs.
- The release key signs what GitHub's build produced. It doesn't show that the build matches the source.
- site/install.ps1, and site/install.sh without OpenSSL 3, check a first install against `SHA256SUMS` only. Updates after it are checked by Cinder itself.
- A build with no release key (`KEYS` empty, as in a fork) checks `SHA256SUMS` only.
- A native plugin runs with Discord's full access. Only the admin publishes one, and it asks before it turns on.
- The server builds the module the admin approves. The admin checks the source against GitHub, but doesn't rebuild the module on their own machine.
- Taking a plugin out of the store doesn't remove it from computers that have it. They show it as Not reviewed.
- A client refuses an index older than the one it cached. A client that has never fetched a newer index can't tell when the store holds a newer one back.
