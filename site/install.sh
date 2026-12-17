#!/bin/sh
# Installs Cinder from its latest release on GitHub:
#
#   curl -fsSL https://cinder.moe/install.sh | sh
#
# Arguments go on to `cinder install`: `sh -s -- --yes` closes Phoenix without
# asking. CINDER_RELEASE_BASE replaces the download address, for tests.
set -eu

fail() {
    printf 'cinder: %s\n' "$*" >&2
    exit 1
}

cleanup() {
    if [ -n "${tmp:-}" ] && [ -d "$tmp" ]; then
        rm -f -- "$tmp/SHA256SUMS" "$tmp/${asset:-cinder}"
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
