# Custom fooyin on a Mac

Every push to the `resumable-playlist-import` branch builds fooyin for Apple Silicon Macs on GitHub
(`.github/workflows/mac-custom.yml`) and publishes it as the `mac-latest` release.

## Set up a Mac (once)

Open Terminal and run:

    curl -fsSL https://raw.githubusercontent.com/nzaglaras-maker/fooyin-custom/resumable-playlist-import/mac/install.sh | bash -s nzaglaras-maker/fooyin-custom

This installs fooyin into Applications, installs yt-dlp, ffmpeg and deno with Homebrew (for the YouTube tab),
and adds a background job that checks for a new build every hour. A new build is installed only while fooyin
is closed.

- Log: `~/Library/Application Support/fooyin-custom-updater/update.log`
- Check now: `bash ~/Library/Application\ Support/fooyin-custom-updater/update.sh`
- Stop auto-updates: `launchctl bootout gui/$(id -u) ~/Library/LaunchAgents/com.fooyin-custom.updater.plist`

Only the program is mirrored. The Mac keeps its own library, playlists and settings.
