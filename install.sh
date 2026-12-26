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

# --- deps (sudo only if something is actually missing) ---
DEPS="qt6-base-dev qt6-image-formats-plugins libqt6svg6 librsvg2-bin fonts-noto-color-emoji libmpv-dev cmake ninja-build g++ ffmpeg poppler-utils tesseract-ocr git curl"
MISSING=""
for pkg in $DEPS; do
    if command -v dpkg >/dev/null 2>&1; then
        dpkg -s "$pkg" >/dev/null 2>&1 || MISSING="$MISSING $pkg"
    else
        MISSING="$MISSING $pkg"
    fi
done
if [ -n "$MISSING" ]; then
    command -v apt-get >/dev/null 2>&1 || die "missing:$MISSING — no apt-get here, install them manually"
    echo "Installing:$MISSING"
    if [ "$(id -u)" = 0 ]; then
        apt-get update && apt-get install -y $MISSING
    elif command -v sudo >/dev/null 2>&1; then
        sudo apt-get update && sudo apt-get install -y $MISSING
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
if [ "$DECKARD" = 1 ]; then
    DEST="$HOME/.local/share/photon"
    TMP=$(mktemp -d)
    trap 'rm -rf "$TMP"' EXIT INT TERM
    echo "Fetching Deckard bundle..."
    # Prefer the clone's own remote; fall back to public https (fresh PC
    # may not have the ssh alias/key the clone was made with).
    REF=""
    if git fetch -q origin deckard-binary 2>/dev/null; then
        REF="origin/deckard-binary"
    elif git fetch -q https://github.com/chairfull/fast-file-browser.git deckard-binary 2>/dev/null; then
        REF="FETCH_HEAD"
    fi
    if [ -n "$REF" ] && git show "$REF:deckard-ffmpeg-linux-x64.tar.gz" > "$TMP/deckard.tar.gz" 2>/dev/null \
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
    cat > "$APPS/photon.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Photon
Comment=Lightning-fast file browser
Exec=$ROOT/build/photon %F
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
