#!/bin/sh
# Installs Cinder from its latest release on GitHub:
#
#   curl -fsSL https://cinder.moe/install.sh | sh
#
# Arguments go on to `cinder install`: `sh -s -- --yes` closes Phoenix without
# asking. CINDER_RELEASE_BASE replaces the download address, and with it
# CINDER_RELEASE_KEY the release key, for tests.
set -eu

# The key that signs Cinder's releases, as `cinder admin release-key` prints
# it. With one, a release is installed only if this key signed its SHA256SUMS.
RELEASE_KEY="AxlzVvvaOu+BTfIH8XQQbOfPt6QoRX/WTrTDDZjVchE="

fail() {
    printf 'cinder: %s\n' "$*" >&2
    exit 1
}

cleanup() {
    if [ -n "${tmp:-}" ] && [ -d "$tmp" ]; then
        rm -f -- "$tmp/SHA256SUMS" "$tmp/SHA256SUMS.sig" "$tmp/statement" "$tmp/key.pem" "$tmp/sig.bin" "$tmp/${asset:-cinder}"
        rmdir -- "$tmp" 2>/dev/null || true
    fi
}

# Prints the HTTP status of downloading $1 to $2.
download() {
    if [ "$fetch" = curl ]; then
        curl -sSL --retry 2 -o "$2" -w '%{http_code}' "$1"
    else
        wget -S -O "$2" "$1" 2>&1 | awk '$1 ~ /^HTTP\// { code = $2 } END { print code }'
    fi
}

# Checks that the release key $1 signed the SHA256SUMS just downloaded, as
# SHA256SUMS.sig says: a line `sig KEY SIGNATURE` over the release's version
# and the SHA-256 of SHA256SUMS.
verify_release() {
    if ! command -v openssl >/dev/null 2>&1 || ! openssl pkeyutl -help 2>&1 | grep -q -- -rawin; then
        printf 'cinder: no OpenSSL 3 here to check the release signature with; checking SHA256SUMS only\n' >&2
        return 0
    fi
    unsigned="The release at $base isn't signed by Cinder's release key. Nothing was installed."
    code="$(download "$base/SHA256SUMS.sig" "$tmp/SHA256SUMS.sig")" || fail "Couldn't download $base/SHA256SUMS.sig."
    case "$code" in
        200) ;;
        404) fail "The release at $base isn't signed. Nothing was installed." ;;
        *) fail "Couldn't download $base/SHA256SUMS.sig (HTTP ${code:-error})." ;;
    esac
    [ "$(sed -n 1p "$tmp/SHA256SUMS.sig")" = cinder-release-v1 ] || fail "$unsigned"
    version="$(awk '$1 == "version" && NF == 2 { print $2; exit }' "$tmp/SHA256SUMS.sig")"
    sig="$(awk -v k="$1" '$1 == "sig" && $2 == k && NF == 3 { print $3; exit }' "$tmp/SHA256SUMS.sig")"
    [ -n "$version" ] && [ -n "$sig" ] || fail "$unsigned"
    case "$version" in
        *[!0-9A-Za-z.-]*) fail "$unsigned" ;;
    esac
    sums_hash="$($hasher "$tmp/SHA256SUMS" | awk '{ print tolower($1) }')"
    printf 'cinder-release-v1\n%s\n%s\n' "$version" "$sums_hash" > "$tmp/statement"
    # An Ed25519 public key file is a fixed header and the key.
    printf '%s\n%s%s\n%s\n' '-----BEGIN PUBLIC KEY-----' MCowBQYDK2VwAyEA "$1" '-----END PUBLIC KEY-----' > "$tmp/key.pem"
    printf '%s\n' "$sig" | openssl base64 -d -A > "$tmp/sig.bin" 2>/dev/null || fail "$unsigned"
    openssl pkeyutl -verify -pubin -inkey "$tmp/key.pem" -rawin -in "$tmp/statement" -sigfile "$tmp/sig.bin" >/dev/null 2>&1 || fail "$unsigned"
}

unavailable() {
    fail "Cinder isn't available for $name on $arch yet."
}

main() {
    base="${CINDER_RELEASE_BASE:-https://github.com/ellipog/cinder/releases/latest/download}"
    base="${base%/}"

    system="$(uname -s)"
    machine="$(uname -m)"
    case "$system" in
        Linux) os=linux name=Linux ;;
        Darwin) os=macos name=macOS ;;
        MINGW* | MSYS* | CYGWIN*) fail "On Windows, run this in PowerShell instead: irm https://cinder.moe/install.ps1 | iex" ;;
        *) fail "Cinder doesn't support $system." ;;
    esac
    case "$machine" in
        x86_64 | amd64) arch=x86_64 ;;
        aarch64 | arm64) arch=arm64 ;;
        *) fail "Cinder doesn't support $machine processors." ;;
    esac
    asset="cinder-$os-$arch"

    if command -v curl >/dev/null 2>&1; then
        fetch=curl
    elif command -v wget >/dev/null 2>&1; then
        fetch=wget
    else
        fail "Install curl or wget, then run this again."
    fi
    if command -v sha256sum >/dev/null 2>&1; then
        hasher=sha256sum
    elif command -v shasum >/dev/null 2>&1; then
        hasher="shasum -a 256"
    else
        fail "Install sha256sum or shasum, then run this again."
    fi

    tmp="$(mktemp -d 2>/dev/null || mktemp -d -t cinder)" || fail "Couldn't make a temporary folder."
    [ -n "$tmp" ] && [ -d "$tmp" ] || fail "Couldn't make a temporary folder."
    trap cleanup EXIT
    trap 'exit 1' HUP INT TERM

    printf 'Downloading %s\n' "$base/SHA256SUMS"
    code="$(download "$base/SHA256SUMS" "$tmp/SHA256SUMS")" || fail "Couldn't download $base/SHA256SUMS."
    case "$code" in
        200) ;;
        404) fail "No Cinder release found at $base." ;;
        *) fail "Couldn't download $base/SHA256SUMS (HTTP ${code:-error})." ;;
    esac
    key="$RELEASE_KEY"
    if [ -n "${CINDER_RELEASE_BASE:-}" ] && [ -n "${CINDER_RELEASE_KEY:-}" ]; then
        key="$CINDER_RELEASE_KEY"
    fi
    if [ -n "$key" ]; then
        verify_release "$key"
    fi
    want="$(awk -v n="$asset" '$2 == n || $2 == "*" n { print tolower($1); exit }' "$tmp/SHA256SUMS")"
    [ -n "$want" ] || unavailable

    printf 'Downloading %s\n' "$base/$asset"
    code="$(download "$base/$asset" "$tmp/$asset")" || fail "Couldn't download $base/$asset."
    case "$code" in
        200) ;;
        404) unavailable ;;
        *) fail "Couldn't download $base/$asset (HTTP ${code:-error})." ;;
    esac
    got="$($hasher "$tmp/$asset" | awk '{ print tolower($1) }')"
    [ "$got" = "$want" ] || fail "The download doesn't match SHA256SUMS. Nothing was installed."
    chmod 755 "$tmp/$asset"

    # Questions go to the terminal, not to the pipe this script came from.
    if [ -t 0 ]; then
        "$tmp/$asset" install "$@"
    elif (: </dev/tty) 2>/dev/null; then
        "$tmp/$asset" install "$@" </dev/tty
    else
        "$tmp/$asset" install "$@" </dev/null
    fi
}

main "$@"
