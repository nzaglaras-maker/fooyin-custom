/*
 * Fooyin
 * Copyright © 2026
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include <core/track.h>

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <stop_token>
#include <utility>
#include <vector>

class QProcess;

namespace Fooyin::YouTube {
constexpr auto YouTubePageId        = "Fooyin.Page.Playback.YouTube";
constexpr auto YtdlpPathSetting     = "YouTube/YtdlpPath";
constexpr auto FormatSetting        = "YouTube/Format";
constexpr auto ExtraArgsSetting     = "YouTube/ExtraArgs";
constexpr auto SearchResultsSetting = "YouTube/SearchResults";
constexpr auto SplitTitleSetting    = "YouTube/SplitArtistTitle";
constexpr auto LoginBrowserSetting  = "YouTube/LoginBrowser";
constexpr auto LoginProfileSetting  = "YouTube/LoginBrowserProfile";
constexpr auto CookiesFileSetting   = "YouTube/CookiesFile";
constexpr auto AudioDirSetting      = "YouTube/AudioDownloadDir";
constexpr auto VideoDirSetting      = "YouTube/VideoDownloadDir";
constexpr auto AudioFormatSetting   = "YouTube/AudioDownloadFormat";
constexpr auto VideoQualitySetting  = "YouTube/VideoDownloadQuality";
constexpr auto FetchDetailsSetting  = "YouTube/FetchDetails";
constexpr auto VideoStreamQualitySetting = "YouTube/VideoStreamQuality";
constexpr auto DefaultVideoStreamQuality = "720";
constexpr auto VideoSyncOffsetSetting    = "YouTube/VideoSyncOffsetMs";
constexpr auto SubtitleLanguageSetting   = "YouTube/SubtitleLanguage";

constexpr auto DefaultAudioFormat   = "mp3";
constexpr auto DefaultVideoQuality  = "1080";

constexpr auto DefaultFormat        = "bestaudio/best";
constexpr int DefaultSearchResults  = 20;
constexpr int ResolveTimeoutMs      = 60 * 1000;
constexpr int ListTimeoutMs         = 3 * 60 * 1000;
//! Videos per yt-dlp process when loading full details for results
constexpr int DetailsBatchSize      = 5;
//! Newest videos listed when a channel is opened
constexpr int ChannelVideoLimit     = 300;

//! Settings shared with decoder/reader worker threads
struct Config
{
    QString ytdlpPath;
    QString format{QString::fromLatin1(DefaultFormat)};
    QString extraArgs;
    int searchResults{DefaultSearchResults};
    bool splitArtistTitle{true};
    //! Browser whose YouTube login yt-dlp reuses (--cookies-from-browser), empty for none
    QString loginBrowser;
    //! Optional browser profile name or path
    QString loginProfile;
    //! Netscape cookies.txt file (--cookies); takes precedence over the browser
    QString cookiesFile;

    //! Download folders (empty: Music/YouTube and Videos/YouTube)
    QString audioDir;
    QString videoDir;
    //! mp3, m4a, opus, flac or "best" (keep the original audio)
    QString audioFormat{QString::fromLatin1(DefaultAudioFormat)};
    //! Maximum video height (e.g. "1080"), or "best"
    QString videoQuality{QString::fromLatin1(DefaultVideoQuality)};
    //! Load full details (likes, upload date, audio quality...) for results in the background
    bool fetchDetails{true};
    //! Maximum height of the video shown while a YouTube track plays (e.g. "720"), or "best"
    QString videoStreamQuality{QString::fromLatin1(DefaultVideoStreamQuality)};
    //! Delays the video against the audio (milliseconds; negative shows it earlier)
    int videoSyncOffsetMs{0};
    //! Language code of the subtitles shown under the video by default (e.g. "en"); empty for none
    QString subtitleLanguage;
};

//! Folder downloaded audio is saved to
[[nodiscard]] QString audioDownloadDir(const Config& config);
//! Folder downloaded videos are saved to
[[nodiscard]] QString videoDownloadDir(const Config& config);

//! Browsers offered for the YouTube login: id (as stored) and display name
[[nodiscard]] QList<std::pair<QString, QString>> loginBrowsers();
//! yt-dlp arguments for the configured login (empty when none)
[[nodiscard]] QStringList loginArgs(const Config& config);
//! True when an error means YouTube wants a signed-in (age-verified) account
[[nodiscard]] bool isLoginRequiredError(const QString& error);

[[nodiscard]] Config config();
void setConfig(const Config& config);

//! The yt-dlp executable to run: the configured path, else one found on PATH / in common places
[[nodiscard]] QString ytdlpExecutable();
//! Deno, which yt-dlp needs to solve YouTube's JS challenges (required for signed-in playback); empty if not found
[[nodiscard]] QString denoExecutable();
//! "--js-runtimes deno:<path>" when Deno is found and the extra args don't already choose a JS runtime
[[nodiscard]] QStringList jsRuntimeArgs(const QStringList& extraArgs);

enum class LinkType : uint8_t
{
    None = 0,
    Video,
    Playlist,
    Channel,
    Search,
    //! A YouTube Music artist page (id: channel id)
    Artist,
    //! A personal feed (id: ":ytrec" home, ":ytsubs" subscriptions, ":ythis" history); needs the YouTube login
    Feed,
};

//! What a search looks for: YouTube videos, playlists or channels, or YouTube Music songs, albums, artists or playlists
enum class SearchType : uint8_t
{
    Videos = 0,
    Playlists,
    Channels,
    Songs,
    Albums,
    Artists,
    MusicPlaylists,
};

//! True for the YouTube Music search types
[[nodiscard]] constexpr bool isMusicSearch(SearchType type)
{
    return type == SearchType::Songs || type == SearchType::Albums || type == SearchType::Artists
        || type == SearchType::MusicPlaylists;
}

//! What a result row is: a playable video, or something that opens to show more results
enum class ItemKind : uint8_t
{
    Video = 0,
    Playlist,
    Channel,
    Album,
    Artist,
};

//! YouTube's own search filters (the values YouTube uses in its "sp" search parameter)
struct SearchFilters
{
    //! 0 any time, 1 last hour, 2 today, 3 this week, 4 this month, 5 this year
    int uploadDate{0};
    //! 0 any, 1 under 4 minutes, 2 over 20 minutes, 3 4-20 minutes
    int duration{0};
    //! 0 relevance, 1 rating, 2 upload date, 3 view count
    int sort{0};

    //! Number of filters that differ from the defaults
    [[nodiscard]] int activeCount() const
    {
        return (uploadDate != 0 ? 1 : 0) + (duration != 0 ? 1 : 0) + (sort != 0 ? 1 : 0);
    }
};

//! The "sp" parameter for a YouTube search with @p filters, restricted to videos, playlists or channels
[[nodiscard]] QString searchFilterParam(const SearchFilters& filters, SearchType type = SearchType::Videos);

struct Link
{
    LinkType type{LinkType::None};
    //! Video id, playlist id or channel id
    QString id;
    //! Search query
    QString query;
    //! Channel URL for handle/custom/user channel links (no channel id)
    QString channelUrl;
    int limit{0};
    int pos{0};
    //! Search filters (searches only)
    SearchFilters filters;
    SearchType searchType{SearchType::Videos};
    //! YouTube Music: continuation token for the next page of results
    QString continuation;

    [[nodiscard]] bool isValid() const
    {
        return type != LinkType::None;
    }
};

//! Parses foo_youtube links (fy+https://..., fy+search://, fy+playlist://, fy+channel://) and plain YouTube URLs
[[nodiscard]] Link parseLink(const QString& path);
[[nodiscard]] bool isYouTubeHost(const QString& host);
[[nodiscard]] bool isValidVideoId(const QString& id);

//! Path stored in playlists for a video: the foo_youtube form, fy+https://www.youtube.com/watch?v=ID
[[nodiscard]] QString videoTrackPath(const QString& videoId);
[[nodiscard]] QString watchUrl(const QString& videoId);
//! What to hand yt-dlp for a link
[[nodiscard]] QString ytdlpTarget(const Link& link);
//! Human readable description for playlist/channel/search links
[[nodiscard]] QString describeLink(const Link& link);

struct VideoInfo
{
    //! Video id; playlist/album id for playlists and albums; channel id for channels and artists
    QString id;
    ItemKind kind{ItemKind::Video};
    QString title;
    QString channel;
    //! Channel (or YouTube Music artist) id, for "Open channel"
    QString channelId;
    //! YouTube Music album id (MPREb_...), for "Open album"
    QString albumId;
    QString artist;
    QString track;
    QString album;
    QString uploadDate;
    QString webpageUrl;
    QString thumbnail;
    uint64_t durationMs{0};
    qint64 viewCount{-1};
    qint64 likeCount{-1};
    int ageLimit{0};
    QString categories;
    QString description;
    bool isLive{false};
    //! True once full details were loaded (not just a search/playlist listing)
    bool detailsLoaded{false};

    // Resolved audio stream
    QString streamUrl;
    QString codec;
    int bitrate{0};
    int sampleRate{0};
    int channels{0};
    qint64 expiresAtMs{0};
};

[[nodiscard]] VideoInfo parseVideo(const QJsonObject& object);
//! Parses the entries of a --flat-playlist -J dump
[[nodiscard]] std::vector<VideoInfo> parseEntries(const QJsonObject& object);
//! Writes video metadata into a playlist track
void applyToTrack(const VideoInfo& info, Track& track, bool splitArtistTitle);
[[nodiscard]] Track trackForVideo(const VideoInfo& info);

//! Common yt-dlp arguments (incl. user extra arguments)
[[nodiscard]] QStringList baseArgs();
//! Arguments to list the videos of a playlist/channel/search link as JSON
[[nodiscard]] QStringList listArgs(const Link& link);
//! Arguments to resolve a single video and its audio stream as JSON
[[nodiscard]] QStringList resolveArgs(const QString& videoId);
//! Sets UTF-8 output and (on Windows) hides the console window
void configureProcess(QProcess& process);
//! Extracts the most useful error line from yt-dlp's stderr
[[nodiscard]] QString errorFromOutput(const QByteArray& stderrData);

struct RunResult
{
    bool ok{false};
    QByteArray output;
    QString error;
};

//! Runs yt-dlp synchronously (for worker threads). Aborts when @p token is stopped.
[[nodiscard]] RunResult runYtdlp(const QStringList& args, int timeoutMs, const std::stop_token& token = {});

/*!
 * Resolves a video's metadata and audio stream URL, using a process-wide cache.
 * Stream URLs expire, so a cached stream is only reused while it has some time left,
 * unless @p forceRefresh is set.
 */
[[nodiscard]] std::optional<VideoInfo> resolveVideo(const QString& videoId, bool forceRefresh,
                                                    const std::stop_token& token, QString* error);
struct ListResult
{
    std::vector<VideoInfo> videos;
    //! Playlist/channel title (or the search query)
    QString title;
    QString error;
    //! YouTube Music: token for the next page (empty when there are no more results)
    QString continuation;
};

//! The link that opens a playlist, album, channel or artist result
[[nodiscard]] Link linkForItem(const VideoInfo& item);

//! Lists the videos of a link (playlist, channel, search or single video) by running yt-dlp synchronously
[[nodiscard]] ListResult listVideos(const Link& link, const std::stop_token& token = {});

/*!
 * Loads full details (and the audio stream, which is cached for playback) for @p videoIds with one yt-dlp run.
 * Videos that fail (private, removed...) are left out.
 */
[[nodiscard]] std::vector<VideoInfo> fetchDetails(const QStringList& videoIds, const std::stop_token& token = {});

/*!
 * Looks up a (video-only where possible) stream URL for showing a video, at most the configured
 * video stream height. Cached while the URL is still valid. Empty on failure (@p error set).
 * @p compatible asks for a plain MP4 with audio and video (plays everywhere, lower quality) instead.
 */
[[nodiscard]] QString resolveVideoStream(const QString& videoId, const std::stop_token& token, QString* error,
                                         bool compatible = false);

struct SubtitleTrack
{
    //! Language code (e.g. "en", "en-US")
    QString language;
    QString name;
    //! WebVTT download URL
    QString url;
    //! Generated by YouTube (auto captions) rather than uploaded
    bool automatic{false};
};

struct SubtitleCue
{
    qint64 startMs{0};
    qint64 endMs{0};
    QString text;
};

//! Lists the subtitles (uploaded first, then auto-generated) available for a video
[[nodiscard]] std::vector<SubtitleTrack> fetchSubtitleTracks(const QString& videoId, const std::stop_token& token,
                                                             QString* error);
//! Parses WebVTT subtitles (YouTube's inline timing and style tags are removed)
[[nodiscard]] std::vector<SubtitleCue> parseWebVtt(const QByteArray& data);

//! True while YouTube is rate limiting or bot-checking us; background lookups pause until it passes
[[nodiscard]] bool youtubeCoolingDown();

//! Returns cached metadata (stream URL may be stale) without running yt-dlp
[[nodiscard]] std::optional<VideoInfo> cachedVideo(const QString& videoId);
void cacheVideo(const VideoInfo& info);
} // namespace Fooyin::YouTube
