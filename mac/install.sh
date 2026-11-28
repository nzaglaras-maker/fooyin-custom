#!/bin/bash
# One-time setup on a Mac: installs the custom fooyin and keeps it updated automatically.
#   curl -fsSL https://raw.githubusercontent.com/OWNER/REPO/resumable-playlist-import/mac/install.sh | bash -s OWNER/REPO

set -euo pipefail

REPO="${1:?usage: install.sh OWNER/REPO}"
BRANCH="resumable-playlist-import"
DIR="$HOME/Library/Application Support/fooyin-custom-updater"
LABEL="com.fooyin-custom.updater"
PLIST="$HOME/Library/LaunchAgents/$LABEL.plist"

mkdir -p "$DIR" "$HOME/Library/LaunchAgents"
echo "$REPO" > "$DIR/repo"
curl -fsSL "https://raw.githubusercontent.com/$REPO/$BRANCH/mac/update.sh" -o "$DIR/update.sh"
chmod +x "$DIR/update.sh"

# Tools the YouTube panel uses: yt-dlp (YouTube), ffmpeg (MP3/WAV conversion), deno (signed-in playback)
if command -v brew > /dev/null 2>&1; then
    brew install yt-dlp ffmpeg deno || echo "Couldn't install yt-dlp/ffmpeg/deno with Homebrew; the YouTube tab needs them."
else
    echo "Homebrew isn't installed. For the YouTube tab, install it from https://brew.sh and then run:"
    echo "  brew install yt-dlp ffmpeg deno"
fi

cat > "$PLIST" << EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>$LABEL</string>
    <key>ProgramArguments</key>
    <array>
        <string>/bin/bash</string>
        <string>$DIR/update.sh</string>
    </array>
    <key>RunAtLoad</key>
    <true/>
    <key>StartInterval</key>
    <integer>3600</integer>
    <key>StandardErrorPath</key>
    <string>$DIR/update.err</string>
</dict>
</plist>
EOF

launchctl bootout "gui/$(id -u)" "$PLIST" 2> /dev/null || true
launchctl bootstrap "gui/$(id -u)" "$PLIST"

echo "Installing the latest build..."
/bin/bash "$DIR/update.sh" || true
tail -n 3 "$DIR/update.log" 2> /dev/null || true
if [ -d /Applications/fooyin.app ]; then
    echo "Done. fooyin is in Applications and checks for a new build every hour."
else
    echo "Set up. fooyin will be installed as soon as the first Mac build is published (checked every hour)."
fi
