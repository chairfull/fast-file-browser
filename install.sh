#!/bin/sh
# Photon on a fresh Kubuntu: deps, build, Deckard bundle, desktop entry.
# Idempotent. Flags: --no-deckard --no-desktop
set -eu
cd "$(dirname "$0")"
ROOT=$(pwd)

DECKARD=1
DESKTOP=1
for arg in "$@"; do
    case "$arg" in
        --no-deckard) DECKARD=0 ;;
        --no-desktop) DESKTOP=0 ;;
        -h|--help)
            echo "usage: ./install.sh [--no-deckard] [--no-desktop]"
            exit 0 ;;
        *) echo "install.sh: unknown flag: $arg" >&2; exit 2 ;;
    esac
done

die() { echo "install.sh: $*" >&2; exit 1; }

# sudo ./install.sh would put Deckard/desktop under /root and leave a
# root-owned build/ the user cannot rebuild into.
if [ "$(id -u)" = 0 ] && [ -n "${SUDO_USER:-}" ]; then
    die "run without sudo (it asks only if deps are missing)"
fi
HOME=${HOME:-$(getent passwd "$(id -u)" | cut -d: -f6)}
[ -n "$HOME" ] || die "HOME unset and no passwd entry"
export HOME

# --- deps (sudo only if something is actually missing) ---
DEPS="qt6-base-dev qt6-image-formats-plugins libqt6svg6 librsvg2-bin fonts-noto-color-emoji libmpv-dev cmake ninja-build g++ ffmpeg poppler-utils tesseract-ocr git curl unzip ccache mold"
# Qt >= 6.8 (Kubuntu 25.04+): libqt6svg6 no longer ships the qsvg
# plugin; qt6-svg-plugins does. On 24.04 that package does not exist
# and naming it would fail the whole apt transaction.
if command -v apt-cache >/dev/null 2>&1 && apt-cache show qt6-svg-plugins >/dev/null 2>&1; then
    DEPS="$DEPS qt6-svg-plugins"
fi
MISSING=""
for pkg in $DEPS; do
    if command -v dpkg >/dev/null 2>&1; then
        # dpkg -s exits 0 for removed (config-files) packages too.
        [ "$(dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null)" = "install ok installed" ] \
            || MISSING="$MISSING $pkg"
    else
        MISSING="$MISSING $pkg"
    fi
done
if [ -n "$MISSING" ]; then
    command -v apt-get >/dev/null 2>&1 || die "missing:$MISSING — no apt-get here, install them manually"
    echo "Installing:$MISSING"
    # Separate statements: under set -e, a failed left side of &&
    # does not exit, and the build then fails confusingly (or a
    # runtime-only dep silently stays missing).
    if [ "$(id -u)" = 0 ]; then
        apt-get update
        apt-get install -y $MISSING
    elif command -v sudo >/dev/null 2>&1; then
        sudo apt-get update
        sudo apt-get install -y $MISSING
    else
        die "missing:$MISSING — no sudo, install them manually"
    fi
else
    echo "Deps: all present."
fi

# --- build ---
./build.sh
[ -x build/photon ] || die "build finished but build/photon is missing"

# --- Deckard bundle (optional, falls back to system ffmpeg/mpv) ---
if [ "$DECKARD" = 1 ] && [ "$(uname -m)" != x86_64 ]; then
    echo "install.sh: Deckard bundle is x86_64 only; system ffmpeg will be used" >&2
    DECKARD=0
fi
if [ "$DECKARD" = 1 ]; then
    DEST="$HOME/.local/share/photon"
    TMP=$(mktemp -d)
    trap 'rm -rf "$TMP"' EXIT INT TERM
    echo "Fetching Deckard bundle..."
    # Prefer the clone's own remote; fall back to public https (fresh PC
    # may not have the ssh alias/key the clone was made with).
    REF=""
    # Only fetch in this clone: a zip extracted inside another repo
    # would otherwise fetch into (and pollute) the parent repo.
    # Explicit refspec: single-branch/shallow clones create no
    # origin/deckard-binary ref from a bare branch fetch.
    if [ "$(git rev-parse --show-toplevel 2>/dev/null)" = "$ROOT" ]; then
        if GIT_TERMINAL_PROMPT=0 git fetch -q origin \
                deckard-binary:refs/remotes/origin/deckard-binary 2>/dev/null; then
            REF="origin/deckard-binary"
        elif GIT_TERMINAL_PROMPT=0 git fetch -q https://github.com/chairfull/fast-file-browser.git deckard-binary 2>/dev/null; then
            REF="FETCH_HEAD"
        fi
    else
        # Not a clone (zip): fetch into a throwaway repo in TMP.
        git init -q "$TMP/repo" 2>/dev/null || true
        if GIT_TERMINAL_PROMPT=0 git -C "$TMP/repo" fetch -q https://github.com/chairfull/fast-file-browser.git deckard-binary 2>/dev/null; then
            REF="FETCH_HEAD"
            SHOWDIR="$TMP/repo"
        fi
    fi
    if [ -n "$REF" ] && git -C "${SHOWDIR:-$ROOT}" show "$REF:deckard-ffmpeg-linux-x64.tar.gz" > "$TMP/deckard.tar.gz" 2>/dev/null \
        && [ -s "$TMP/deckard.tar.gz" ]; then
        mkdir -p "$DEST"
        tar xzf "$TMP/deckard.tar.gz" -C "$DEST"
        if [ -x "$DEST/deckard-ffmpeg/ffmpeg" ]; then
            echo "Deckard: $DEST/deckard-ffmpeg (🚀 in Photon = active)"
        else
            echo "install.sh: warning: Deckard extracted but ffmpeg not executable; system ffmpeg will be used" >&2
        fi
    else
        echo "install.sh: warning: could not fetch Deckard bundle (offline?); system ffmpeg will be used" >&2
    fi
    rm -rf "$TMP"
    trap - EXIT INT TERM
fi

# --- desktop entry ---
if [ "$DESKTOP" = 1 ]; then
    APPS="$HOME/.local/share/applications"
    mkdir -p "$APPS"
    ICON="system-file-manager"
    for candidate in "$ROOT"/icon.png "$ROOT"/icon.svg "$ROOT"/docs/icon.png "$ROOT"/docs/icon.svg; do
        [ -f "$candidate" ] && ICON="$candidate" && break
    done
    # Desktop-entry Exec: quote the path (spaces) and escape
    # " ` $ \ and % (field-code introducer) inside it.
    EXEC_PATH=$(printf '%s' "$ROOT/build/photon" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/`/\\`/g' -e 's/\$/\\$/g' -e 's/%/%%/g')
    cat > "$APPS/photon.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Photon
Comment=Lightning-fast file browser
Exec="$EXEC_PATH" %F
TryExec=$ROOT/build/photon
Icon=$ICON
Terminal=false
Categories=Qt;KDE;Utility;FileManager;
MimeType=inode/directory;
StartupNotify=true
EOF
    command -v update-desktop-database >/dev/null 2>&1 \
        && update-desktop-database "$APPS" >/dev/null 2>&1 || true
    echo "Desktop entry: $APPS/photon.desktop"
fi

echo
echo "Run: $ROOT/build/photon"
