#!/bin/sh
# install.sh — installs finterm on Linux (x86-64) from a terminal:
#
#   curl -fsSL https://yumima.github.io/finterm/install.sh | sh
#
# It reads the release manifest the app's own updater reads (updates.json),
# downloads that AppImage, checks its SHA-256, and has the AppImage install
# itself (`--install`): ~/Applications/finterm.AppImage, a menu entry, a dock
# favourite on GNOME and a `finterm` command. No root. Run again, it updates
# the installed one. Everything after that — updates, uninstall — is the
# app's, exactly as after an install from the downloaded file.
#
# Options, passed on to the AppImage's --install (… | sh -s -- --replace):
#   --replace        replace an installed finterm whose version is not known
#   --no-favourite   do not add finterm to the GNOME dock
#
# It adds one to the count of downloads by country on https://yumima.github.io/
# (the country and nothing else is kept). DO_NOT_TRACK=1 or FINTERM_NO_COUNT=1
# in the environment turns that off; automated runs (CI) are not counted.
#
# (All of it is inside main, called on the last line: a download of this
# script cut short runs nothing.)

set -u

MANIFEST_URL="${FINTERM_INSTALL_MANIFEST:-https://raw.githubusercontent.com/yumima/finterm/main/updates.json}"
# (FINTERM_INSTALL_MANIFEST / FINTERM_INSTALL_RELEASES: for the test, which
# serves both from a folder.)
RELEASES="${FINTERM_INSTALL_RELEASES:-https://github.com/yumima/finterm/releases/download/}"
ONE_LINE="curl -fsSL https://yumima.github.io/finterm/install.sh | sh"

say() { printf '%s\n' "$*"; }
die() { printf 'finterm install: %s\n' "$*" >&2; exit 1; }

fetch() { # url [file] — to the file, else to stdout
    if command -v curl >/dev/null 2>&1; then
        if [ $# -eq 2 ]; then
            if [ -t 2 ]; then curl -fL --progress-bar -o "$2" "$1"; else curl -fsSL -o "$2" "$1"; fi
        else
            curl -fsSL "$1"
        fi
    else
        if [ $# -ne 2 ]; then wget -nv -O - "$1"
        elif [ -t 2 ]; then wget -q --show-progress -O "$2" "$1"
        else wget -nv -O "$2" "$1"; fi
    fi
}

# One more download, for the map: behind the install's back, which neither waits
# for it nor minds when it fails. Not from the test (a manifest of its own).
count() {
    [ -z "${CI:-}${FINTERM_NO_COUNT:-}${FINTERM_INSTALL_MANIFEST:-}" ] || return 0
    case "${DO_NOT_TRACK:-0}" in 0) ;; *) return 0 ;; esac
    say "(Counted by country only, for the map on yumima.github.io; DO_NOT_TRACK=1 turns that off.)"
    to="https://yumima-downloads.yumima.workers.dev/hit?p=finterm"
    if command -v curl >/dev/null 2>&1; then curl -fsS -m 10 -X POST "${to}"
    else wget -q -T 10 -t 1 -O /dev/null --post-data= "${to}"; fi >/dev/null 2>&1 </dev/null &
}

# One string field of the manifest's "linux-x64" entry (an entry holds no
# nested object, so it ends at its first closing brace).
field() { # manifest, name
    printf '%s' "$1" | tr -d '\n\r' |
        sed -n 's/.*"linux-x64"[[:space:]]*:[[:space:]]*{\([^{}]*\)}.*/\1/p' |
        sed -n 's/.*"'"$2"'"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p'
}

# One string field of what `--install` printed (a JSON object on one line).
answer() { # file, name
    tr -d '\n\r' <"$1" |
        sed -nE 's/.*"'"$2"'"[[:space:]]*:[[:space:]]*"(([^"\\]|\\.)*)".*/\1/p' |
        sed 's/\\"/"/g; s/\\\\/\\/g'
}

main() {
    opts=""
    for a in "$@"; do
        case "$a" in
            --replace | --no-favourite) opts="${opts} $a" ;;
            *) die "unknown option: $a (options: --replace, --no-favourite)" ;;
        esac
    done
    # Under sudo this would install into root's home, and the menu entry and
    # the `finterm` command would not be the user's.
    if [ "$(id -u)" -eq 0 ] && [ -n "${SUDO_USER:-}" ] && [ "${SUDO_USER}" != "root" ]; then
        die "do not run this with sudo: finterm installs into your own home folder and needs no root. Run it again without sudo."
    fi
    [ "$(uname -s)" = "Linux" ] ||
        die "this script is for Linux; Windows and macOS downloads are at https://yumima.github.io/finterm/download/"
    case "$(uname -m)" in
        x86_64 | amd64) ;;
        *) die "finterm for Linux is built for x86-64 only (this is $(uname -m))" ;;
    esac
    command -v curl >/dev/null 2>&1 || command -v wget >/dev/null 2>&1 || die "curl or wget is needed"
    command -v sha256sum >/dev/null 2>&1 || die "sha256sum is needed (package: coreutils)"
    [ -n "${HOME:-}" ] && [ -d "${HOME}" ] || die "no home folder to install into (HOME is not set)"

    manifest="$(fetch "${MANIFEST_URL}")" || die "cannot read the release list: ${MANIFEST_URL}"
    version="$(field "${manifest}" latest-version)"
    url="$(field "${manifest}" download-url)"
    sum="$(field "${manifest}" sha256)"
    # (An error page or a proxy's sign-in page instead of the list ends here.)
    printf '%s' "${version}" | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$' ||
        die "the release list has no Linux version (unexpected content from ${MANIFEST_URL})"
    printf '%s' "${sum}" | grep -Eq '^[0-9a-f]{64}$' || die "the release list has no checksum for ${version}"
    case "${url}" in
        "${RELEASES}"*) ;;
        *) die "the release list names a download outside finterm's releases: ${url}" ;;
    esac

    cache="${XDG_CACHE_HOME:-${HOME}/.cache}"
    mkdir -p "${cache}" || die "cannot create ${cache}"
    tmp="$(mktemp -d "${cache}/finterm-install.XXXXXX")" || die "cannot create a folder under ${cache}"
    trap 'rm -rf "${tmp}"' EXIT
    trap 'exit 130' HUP INT TERM
    image="${tmp}/finterm-${version}-linux-x64.AppImage"

    say "Downloading finterm ${version}..."
    fetch "${url}" "${image}" || die "the download failed: ${url}"
    got="$(sha256sum "${image}" | cut -d' ' -f1)"
    [ "${got}" = "${sum}" ] ||
        die "the download does not match its checksum (expected ${sum}, got ${got}); nothing was installed"
    count
    chmod +x "${image}" || die "cannot make the download executable"

    target="${HOME}/Applications/finterm.AppImage"
    if [ -e "${target}" ]; then update=1; else update=0; fi

    say "Installing..."
    # Unpacked for this one run: having FUSE's tools does not mean an image
    # can be mounted here (a container). And no window is shown, so no display
    # is needed (a server, an ssh session).
    # shellcheck disable=SC2086 # opts: checked words, split on purpose
    if ! APPIMAGE_EXTRACT_AND_RUN=1 QT_QPA_PLATFORM=offscreen "${image}" --install ${opts} >"${tmp}/out" 2>"${tmp}/err"; then
        why="$(answer "${tmp}/out" error)"
        [ -n "${why}" ] || why="$(tail -n 5 "${tmp}/err")"
        case "${why}" in
            *"--install --replace"*) why="${why} — here: ${ONE_LINE} -s -- --replace" ;;
        esac
        die "finterm ${version} could not install itself: ${why:-no reason given}"
    fi

    say ""
    warning="$(answer "${tmp}/out" warning)"
    if [ "${update}" -eq 1 ]; then
        say "finterm is updated to ${version}: ${target}"
        say "If finterm is open, quit and start it again to use the new version."
    else
        say "finterm ${version} is installed: ${target}"
    fi
    if [ -n "${warning}" ]; then
        # (Installed, but without its menu entry or its command: the app says which, and what to do.)
        say "${warning}"
    else
        [ "${update}" -eq 1 ] || say "Start it from the applications menu, or run: finterm"
        case ":${PATH}:" in
            *":${HOME}/.local/bin:"*) ;;
            *) say "(${HOME}/.local/bin is not on your PATH yet: log out and in, or run ${HOME}/.local/bin/finterm)" ;;
        esac
    fi
    if ! command -v fusermount3 >/dev/null 2>&1 && ! command -v fusermount >/dev/null 2>&1; then
        say "FUSE is not installed: finterm still runs, unpacking itself at each start, which is slower."
        say "Ubuntu/Debian: sudo apt install fuse3"
    fi
    [ "${update}" -eq 1 ] || say "The first start sets up finterm's Python tools: a large download, once."
}

main "$@"
