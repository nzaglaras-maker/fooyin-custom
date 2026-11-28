#!/bin/bash
# Installs the newest Mac build of the custom fooyin (the "mac-latest" GitHub release) into /Applications.
# Run hourly by launchd (see install.sh). It never replaces fooyin while it's running: a new build waits until
# fooyin is closed. Log: ~/Library/Application Support/fooyin-custom-updater/update.log

set -euo pipefail

DIR="$HOME/Library/Application Support/fooyin-custom-updater"
LOG="$DIR/update.log"
APP="/Applications/fooyin.app"
REPO="$(cat "$DIR/repo")"
BRANCH="resumable-playlist-import"
BASE="https://github.com/$REPO/releases/download/mac-latest"

log() { echo "$(date '+%Y-%m-%d %H:%M:%S') $*" >> "$LOG"; }

# Keep this script itself up to date
if latest=$(curl -fsSL "https://raw.githubusercontent.com/$REPO/$BRANCH/mac/update.sh" 2> /dev/null); then
    if [ -n "$latest" ] && [ "$latest" != "$(cat "$0")" ]; then
        printf '%s\n' "$latest" > "$DIR/update.sh.new" && mv "$DIR/update.sh.new" "$DIR/update.sh"
        chmod +x "$DIR/update.sh"
        log "updater script updated"
        exec /bin/bash "$DIR/update.sh"
    fi
fi

if ! remote=$(curl -fsSL "$BASE/fooyin-mac-arm64.version" 2> /dev/null); then
    log "no Mac build published yet (or offline)"
    exit 0
fi
current=$(cat "$DIR/installed.version" 2> /dev/null || true)
if [ "$remote" = "$current" ] && [ -d "$APP" ]; then
    exit 0
fi
if pgrep -xq fooyin; then
    log "new build ${remote%% *} is ready; it will be installed after fooyin is closed"
    exit 0
fi

tmp=$(mktemp -d)
cleanup() {
    hdiutil detach "$tmp/mnt" -quiet 2> /dev/null || true
    rm -rf "$tmp"
}
trap cleanup EXIT

log "downloading build ${remote%% *}"
curl -fsSL -o "$tmp/fooyin.dmg" "$BASE/fooyin-mac-arm64.dmg"
expected="${remote#* }"
actual=$(shasum -a 256 "$tmp/fooyin.dmg" | cut -d' ' -f1)
if [ "$expected" != "$actual" ]; then
    log "download doesn't match its checksum; skipped (will retry next hour)"
    exit 1
fi

hdiutil attach "$tmp/fooyin.dmg" -nobrowse -readonly -mountpoint "$tmp/mnt" -quiet
src=$(find "$tmp/mnt" -maxdepth 1 -name '*.app' | head -n 1)
if [ -z "$src" ]; then
    log "no app found in the download"
    exit 1
fi

rm -rf "$APP.new"
ditto "$src" "$APP.new"
# The build isn't signed by a registered developer: clear the download flag and sign it locally so macOS opens it
xattr -dr com.apple.quarantine "$APP.new" 2> /dev/null || true
codesign --force --deep --sign - "$APP.new" > /dev/null 2>&1 || true
rm -rf "$APP"
mv "$APP.new" "$APP"

echo "$remote" > "$DIR/installed.version"
log "installed build ${remote%% *}"
