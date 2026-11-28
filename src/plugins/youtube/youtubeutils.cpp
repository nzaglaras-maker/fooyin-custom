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

#include "youtubeutils.h"

#include "youtubemusic.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Q_LOGGING_CATEGORY(YOUTUBE, "fy.youtube")

using namespace Qt::StringLiterals;

namespace {
std::mutex& configMutex()
{
    static std::mutex mutex;
    return mutex;
}

Fooyin::YouTube::Config& configStore()
{
    static Fooyin::YouTube::Config config;
    return config;
}

std::mutex& cacheMutex()
{
    static std::mutex mutex;
    return mutex;
}

QHash<QString, Fooyin::YouTube::VideoInfo>& cacheStore()
{
    static QHash<QString, Fooyin::YouTube::VideoInfo> cache;
    return cache;
}

//! Minimum time a cached stream URL must still be valid for to be reused
constexpr qint64 StreamExpiryMarginMs = 20LL * 60 * 1000;
//! Assumed lifetime of a stream URL without an expire parameter
constexpr qint64 DefaultStreamLifetimeMs = 3LL * 60 * 60 * 1000;

QString jsonString(const QJsonObject& object, const char* key)
{
    const QJsonValue value = object.value(QLatin1String{key});
    if(value.isString()) {
        return value.toString().trimmed();
    }
    if(value.isDouble()) {
        return QString::number(value.toDouble(), 'g', 15);
    }
    return {};
}

//! Decodes a query value, treating '+' as a space like HTML forms (foo_youtube encodes queries this way)
QString formQueryValue(const QUrl& url, const QString& key)
{
    QString query = url.query(QUrl::FullyEncoded);
    query.replace(u'+', u"%20"_s);
    return QUrlQuery{query}.queryItemValue(key, QUrl::FullyDecoded).trimmed();
}

qint64 streamExpiry(const QString& streamUrl)
{
    const QUrl url{streamUrl};
    bool ok{false};
    qint64 expire = QUrlQuery{url}.queryItemValue(u"expire"_s).toLongLong(&ok);
    if(!ok) {
        static const QRegularExpression pathExpire{uR"(/expire/(\d+))"_s};
        const auto match = pathExpire.match(url.path());
        if(match.hasMatch()) {
            expire = match.captured(1).toLongLong(&ok);
        }
    }
    if(ok && expire > 0) {
        return expire * 1000;
    }
    return QDateTime::currentMSecsSinceEpoch() + DefaultStreamLifetimeMs;
}

QString prettyCodec(const QString& codec)
{
    const QString lower = codec.toLower();
    if(lower.startsWith("opus"_L1)) {
        return u"Opus"_s;
    }
    if(lower.startsWith("mp4a"_L1) || lower == "aac"_L1) {
        return u"AAC"_s;
    }
    if(lower.startsWith("vorbis"_L1)) {
        return u"Vorbis"_s;
    }
    if(lower == "none"_L1) {
        return {};
    }
    return codec;
}

QString stripTopic(QString channel)
{
    if(channel.endsWith(" - Topic"_L1)) {
        channel.chop(8);
    }
    return channel.trimmed();
}

//! Most recently used LibreWolf profile folder (yt-dlp reads it as a Firefox profile)
QString libreWolfProfile()
{
    const QStringList bases{
        QDir::homePath() + "/AppData/Roaming/librewolf/Profiles"_L1,
        QDir::homePath() + "/Library/Application Support/librewolf/Profiles"_L1,
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/librewolf/Profiles"_L1,
        QDir::homePath() + "/.librewolf"_L1,
    };

    QString best;
    QDateTime bestTime;
    for(const QString& base : bases) {
        const QDir dir{base};
        const auto entries = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for(const QFileInfo& entry : entries) {
            const QFileInfo cookies{entry.absoluteFilePath() + "/cookies.sqlite"_L1};
            if(cookies.isFile() && (best.isEmpty() || cookies.lastModified() > bestTime)) {
                best     = entry.absoluteFilePath();
                bestTime = cookies.lastModified();
            }
        }
    }
    return best;
}

//! Where package managers put command-line tools. Apps started from the macOS Dock or Finder don't get the shell's
//! PATH, so Homebrew's yt-dlp, ffmpeg and deno aren't on PATH there.
QStringList toolDirs()
{
    return {u"/opt/homebrew/bin"_s, u"/usr/local/bin"_s, QDir::homePath() + "/.local/bin"_L1,
            QDir::homePath() + "/bin"_L1};
}
} // namespace

namespace Fooyin::YouTube {
Config config()
{
    const std::scoped_lock lock{configMutex()};
    return configStore();
}

void setConfig(const Config& config)
{
    const std::scoped_lock lock{configMutex()};
    configStore() = config;
}

QString ytdlpExecutable()
{
    const QString configured = config().ytdlpPath.trimmed();
    if(!configured.isEmpty()) {
        return QDir::fromNativeSeparators(configured);
    }

    if(const QString onPath = QStandardPaths::findExecutable(u"yt-dlp"_s); !onPath.isEmpty()) {
        return onPath;
    }

    QStringList candidates{
        QCoreApplication::applicationDirPath() + "/yt-dlp.exe"_L1,
        QCoreApplication::applicationDirPath() + "/yt-dlp"_L1,
        QDir::homePath() + "/bin/yt-dlp.exe"_L1,
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + "/Microsoft/WinGet/Links/yt-dlp.exe"_L1,
    };
    for(const QString& dir : toolDirs()) {
        candidates.push_back(dir + "/yt-dlp"_L1);
    }
    for(const QString& candidate : candidates) {
        if(QFileInfo{candidate}.isFile()) {
            return candidate;
        }
    }

    return u"yt-dlp"_s;
}

QString audioDownloadDir(const Config& config)
{
    if(const QString dir = config.audioDir.trimmed(); !dir.isEmpty()) {
        return QDir::fromNativeSeparators(dir);
    }
    return QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/YouTube"_L1;
}

QString videoDownloadDir(const Config& config)
{
    if(const QString dir = config.videoDir.trimmed(); !dir.isEmpty()) {
        return QDir::fromNativeSeparators(dir);
    }
    return QStandardPaths::writableLocation(QStandardPaths::MoviesLocation) + "/YouTube"_L1;
}

QString denoExecutable()
{
    // Signed-in requests use YouTube clients whose stream URLs need a JS challenge solved. yt-dlp only finds Deno on
    // PATH, and fooyin may have been started before Deno was installed, so look in the usual install locations too.
    static QString cached;
    static std::mutex mutex;
    const std::scoped_lock lock{mutex};
    if(!cached.isEmpty() && QFileInfo{cached}.isFile()) {
        return cached;
    }

    QStringList candidates;
    if(const QString onPath = QStandardPaths::findExecutable(u"deno"_s); !onPath.isEmpty()) {
        candidates.push_back(onPath);
    }
    candidates.push_back(QDir::homePath() + "/.deno/bin/deno.exe"_L1);
    candidates.push_back(QDir::homePath() + "/.deno/bin/deno"_L1);
    for(const QString& dir : toolDirs()) {
        candidates.push_back(dir + "/deno"_L1);
    }

    const QString wingetDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/Microsoft/WinGet"_L1;
    candidates.push_back(wingetDir + "/Links/deno.exe"_L1);
    const QDir packages{wingetDir + "/Packages"_L1};
    for(const QString& dir : packages.entryList({u"DenoLand.Deno_*"_s}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        candidates.push_back(packages.filePath(dir) + "/deno.exe"_L1);
    }

    for(const QString& candidate : std::as_const(candidates)) {
        if(QFileInfo{candidate}.isFile()) {
            cached = QDir::fromNativeSeparators(candidate);
            return cached;
        }
    }
    return {};
}

QStringList jsRuntimeArgs(const QStringList& extraArgs)
{
    if(std::ranges::any_of(extraArgs, [](const QString& arg) {
           return arg.startsWith("--js-runtimes"_L1) || arg == "--no-js-runtimes"_L1;
       })) {
        return {};
    }
    if(const QString deno = denoExecutable(); !deno.isEmpty()) {
        return {u"--js-runtimes"_s, u"deno:"_s + deno};
    }
    return {};
}

QList<std::pair<QString, QString>> loginBrowsers()
{
    return {
        {u"librewolf"_s, u"LibreWolf"_s}, {u"firefox"_s, u"Firefox"_s}, {u"chrome"_s, u"Google Chrome"_s},
        {u"edge"_s, u"Microsoft Edge"_s}, {u"opera"_s, u"Opera"_s},     {u"brave"_s, u"Brave"_s},
        {u"vivaldi"_s, u"Vivaldi"_s},     {u"chromium"_s, u"Chromium"_s},
    };
}

QStringList loginArgs(const Config& cfg)
{
    if(const QString file = cfg.cookiesFile.trimmed(); !file.isEmpty()) {
        return {u"--cookies"_s, QDir::toNativeSeparators(file)};
    }

    const QString browser = cfg.loginBrowser.trimmed().toLower();
    if(browser.isEmpty()) {
        return {};
    }

    QString profile = cfg.loginProfile.trimmed();
    QString name    = browser;
    if(browser == "librewolf"_L1) {
        name = u"firefox"_s;
        if(profile.isEmpty()) {
            profile = libreWolfProfile();
        }
    }

    return {u"--cookies-from-browser"_s, profile.isEmpty() ? name : name + u':' + QDir::toNativeSeparators(profile)};
}

bool isLoginRequiredError(const QString& error)
{
    return error.contains("confirm your age"_L1, Qt::CaseInsensitive)
        || error.contains("age-restricted"_L1, Qt::CaseInsensitive)
        || error.contains("inappropriate for some users"_L1, Qt::CaseInsensitive)
        || error.contains("Sign in to confirm"_L1, Qt::CaseInsensitive)
        || error.contains("--cookies"_L1, Qt::CaseInsensitive);
}

bool isYouTubeHost(const QString& host)
{
    const QString lower = host.toLower();
    return lower == "youtube.com"_L1 || lower.endsWith(".youtube.com"_L1) || lower == "youtu.be"_L1
        || lower == "youtube-nocookie.com"_L1 || lower.endsWith(".youtube-nocookie.com"_L1);
}

bool isValidVideoId(const QString& id)
{
    static const QRegularExpression pattern{uR"(^[A-Za-z0-9_-]{11}$)"_s};
    return pattern.match(id).hasMatch();
}

Link parseLink(const QString& path)
{
    QString input = path.trimmed();
    if(input.isEmpty()) {
        return {};
    }

    if(input.startsWith("fy+"_L1, Qt::CaseInsensitive)) {
        input = input.mid(3);
        const QUrl url{input};
        const QString scheme = url.scheme().toLower();

        if(scheme == "search"_L1) {
            Link link;
            link.type  = LinkType::Search;
            link.query = formQueryValue(url, u"query"_s);
            link.limit = formQueryValue(url, u"limit"_s).toInt();
            link.pos   = formQueryValue(url, u"pos"_s).toInt();
            return link.query.isEmpty() ? Link{} : link;
        }
        if(scheme == "playlist"_L1 || scheme == "channel"_L1) {
            Link link;
            link.type = scheme == "playlist"_L1 ? LinkType::Playlist : LinkType::Channel;
            link.id   = formQueryValue(url, u"id"_s);
            return link.id.isEmpty() ? Link{} : link;
        }
        if(scheme != "http"_L1 && scheme != "https"_L1) {
            return {};
        }
    }

    const QUrl url{input};
    const QString scheme = url.scheme().toLower();
    if((scheme != "http"_L1 && scheme != "https"_L1) || !isYouTubeHost(url.host())) {
        return {};
    }

    const QString host     = url.host().toLower();
    const QUrlQuery query{url};
    const QStringList segs = url.path().split(u'/', Qt::SkipEmptyParts);

    if(host == "youtu.be"_L1) {
        if(!segs.isEmpty() && isValidVideoId(segs.constFirst())) {
            return {.type = LinkType::Video, .id = segs.constFirst()};
        }
        return {};
    }

    if(segs.isEmpty()) {
        return {};
    }

    const QString first = segs.constFirst();

    if(first == "watch"_L1) {
        if(const QString id = query.queryItemValue(u"v"_s); isValidVideoId(id)) {
            return {.type = LinkType::Video, .id = id};
        }
        if(const QString list = query.queryItemValue(u"list"_s); !list.isEmpty()) {
            return {.type = LinkType::Playlist, .id = list};
        }
        return {};
    }

    if(first == "playlist"_L1) {
        if(const QString list = query.queryItemValue(u"list"_s); !list.isEmpty()) {
            return {.type = LinkType::Playlist, .id = list};
        }
        return {};
    }

    if((first == "shorts"_L1 || first == "embed"_L1 || first == "live"_L1 || first == "v"_L1) && segs.size() > 1
       && isValidVideoId(segs.at(1))) {
        return {.type = LinkType::Video, .id = segs.at(1)};
    }

    if(first == "channel"_L1 && segs.size() > 1) {
        return {.type = LinkType::Channel, .id = segs.at(1)};
    }

    if(first.startsWith(u'@') || ((first == "c"_L1 || first == "user"_L1) && segs.size() > 1)) {
        const QString base = first.startsWith(u'@') ? first : first + u'/' + segs.at(1);
        return {.type = LinkType::Channel, .channelUrl = u"https://www.youtube.com/"_s + base};
    }

    if(first == "results"_L1) {
        if(const QString q = query.queryItemValue(u"search_query"_s, QUrl::FullyDecoded); !q.isEmpty()) {
            return {.type = LinkType::Search, .query = QString{q}.replace(u'+', u' ')};
        }
    }

    return {};
}

QString videoTrackPath(const QString& videoId)
{
    return u"fy+https://www.youtube.com/watch?v="_s + videoId;
}

QString watchUrl(const QString& videoId)
{
    return u"https://www.youtube.com/watch?v="_s + videoId;
}

QString ytdlpTarget(const Link& link)
{
    switch(link.type) {
        case LinkType::Video:
            return watchUrl(link.id);
        case LinkType::Playlist:
            // Mixes ("RD" + video id) need a seed video
            if(link.id.startsWith("RD"_L1) && link.id.size() == 13 && isValidVideoId(link.id.mid(2))) {
                return u"https://www.youtube.com/watch?v=%1&list=%2"_s.arg(link.id.mid(2), link.id);
            }
            // YouTube Music album ids; yt-dlp redirects these to the album's playlist
            if(link.id.startsWith("MPREb"_L1)) {
                return u"https://music.youtube.com/browse/"_s + link.id;
            }
            return u"https://www.youtube.com/playlist?list="_s + link.id;
        case LinkType::Channel:
            if(!link.channelUrl.isEmpty()) {
                return link.channelUrl + "/videos"_L1;
            }
            return u"https://www.youtube.com/channel/%1/videos"_s.arg(link.id);
        case LinkType::Search:
            // The results page (unlike "ytsearch:") supports YouTube's filters and includes view counts.
            // Percent-encode by hand: a literal '+' would be read as a space.
            return u"https://www.youtube.com/results?search_query=%1&sp=%2"_s.arg(
                QString::fromLatin1(QUrl::toPercentEncoding(link.query)),
                QString::fromLatin1(QUrl::toPercentEncoding(searchFilterParam(link.filters, link.searchType))));
        case LinkType::Artist:
            return u"https://music.youtube.com/channel/"_s + link.id;
        case LinkType::Feed:
            return link.id;
        case LinkType::None:
            break;
    }
    return {};
}

QString searchFilterParam(const SearchFilters& filters, SearchType type)
{
    // A small protobuf message: field 1 = sort order, field 2 = filters (1 upload date, 2 type, 3 duration).
    // Upload date and duration only apply to videos.
    const bool videos = type == SearchType::Videos || isMusicSearch(type);
    char typeValue{0x01}; // video
    if(type == SearchType::Channels) {
        typeValue = 0x02;
    }
    else if(type == SearchType::Playlists) {
        typeValue = 0x03;
    }

    QByteArray inner;
    if(videos && filters.uploadDate > 0) {
        inner.append(char{0x08}).append(static_cast<char>(filters.uploadDate));
    }
    inner.append(char{0x10}).append(typeValue);
    if(videos && filters.duration > 0) {
        inner.append(char{0x18}).append(static_cast<char>(filters.duration));
    }

    QByteArray message;
    if(filters.sort > 0) {
        message.append(char{0x08}).append(static_cast<char>(filters.sort));
    }
    message.append(char{0x12}).append(static_cast<char>(inner.size())).append(inner);
    return QString::fromLatin1(message.toBase64());
}

QString describeLink(const Link& link)
{
    switch(link.type) {
        case LinkType::Video:
            return QCoreApplication::translate("YouTube", "YouTube video %1").arg(link.id);
        case LinkType::Playlist:
            return QCoreApplication::translate("YouTube", "YouTube playlist %1").arg(link.id);
        case LinkType::Channel:
            return QCoreApplication::translate("YouTube", "YouTube channel %1")
                .arg(link.id.isEmpty() ? link.channelUrl : link.id);
        case LinkType::Search:
            return QCoreApplication::translate("YouTube", "YouTube search: %1").arg(link.query);
        case LinkType::Artist:
            return QCoreApplication::translate("YouTube", "YouTube Music artist %1").arg(link.id);
        case LinkType::Feed:
            return QCoreApplication::translate("YouTube", "your YouTube feed");
        case LinkType::None:
            break;
    }
    return {};
}

VideoInfo parseVideo(const QJsonObject& object)
{
    VideoInfo info;
    info.id      = jsonString(object, "id");
    info.title   = jsonString(object, "title");
    info.channel = jsonString(object, "channel");
    if(info.channel.isEmpty()) {
        info.channel = jsonString(object, "uploader");
    }
    info.channelId = jsonString(object, "channel_id");
    info.artist    = jsonString(object, "artist");
    if(info.artist.isEmpty()) {
        info.artist = jsonString(object, "creator");
    }
    info.track      = jsonString(object, "track");
    info.album      = jsonString(object, "album");
    info.uploadDate = jsonString(object, "upload_date");
    info.webpageUrl = jsonString(object, "webpage_url");
    if(info.webpageUrl.isEmpty() && isValidVideoId(info.id)) {
        info.webpageUrl = watchUrl(info.id);
    }
    info.thumbnail = jsonString(object, "thumbnail");
    if(info.thumbnail.isEmpty()) {
        const QJsonArray thumbs = object.value("thumbnails"_L1).toArray();
        if(!thumbs.isEmpty()) {
            info.thumbnail = jsonString(thumbs.last().toObject(), "url");
        }
    }
    if(info.uploadDate.isEmpty()) {
        // Some listings only give a timestamp
        const qint64 timestamp = object.value("timestamp"_L1).toInteger(object.value("release_timestamp"_L1).toInteger());
        if(timestamp > 0) {
            info.uploadDate = QDateTime::fromSecsSinceEpoch(timestamp, QTimeZone::UTC).toString(u"yyyyMMdd"_s);
        }
    }
    info.durationMs = static_cast<uint64_t>(std::max(0.0, object.value("duration"_L1).toDouble()) * 1000.0);
    if(const QJsonValue views = object.value("view_count"_L1); views.isDouble()) {
        info.viewCount = static_cast<qint64>(views.toDouble());
    }
    if(const QJsonValue likes = object.value("like_count"_L1); likes.isDouble()) {
        info.likeCount = static_cast<qint64>(likes.toDouble());
    }
    info.ageLimit = object.value("age_limit"_L1).toInt();
    QStringList categories;
    for(const auto& category : object.value("categories"_L1).toArray()) {
        categories.push_back(category.toString());
    }
    info.categories  = categories.join(", "_L1);
    info.description = jsonString(object, "description");
    info.isLive     = object.value("is_live"_L1).toBool() || jsonString(object, "live_status") == "is_live"_L1;

    // With a single selected format the stream details are at the top level
    QJsonObject format = object;
    if(jsonString(object, "url").isEmpty()) {
        const QJsonArray requested = object.value("requested_formats"_L1).toArray();
        for(const auto& value : requested) {
            const QJsonObject candidate = value.toObject();
            if(jsonString(candidate, "acodec") != "none"_L1) {
                format = candidate;
                break;
            }
        }
    }

    const QString url = jsonString(format, "url");
    if(url.startsWith("http"_L1)) {
        info.streamUrl   = url;
        info.expiresAtMs = streamExpiry(url);
        info.codec       = prettyCodec(jsonString(format, "acodec"));
        info.bitrate     = static_cast<int>(format.value("abr"_L1).toDouble());
        if(info.bitrate <= 0) {
            info.bitrate = static_cast<int>(format.value("tbr"_L1).toDouble());
        }
        info.sampleRate = format.value("asr"_L1).toInt();
        info.channels   = format.value("audio_channels"_L1).toInt();
    }

    return info;
}

std::vector<VideoInfo> parseEntries(const QJsonObject& object)
{
    std::vector<VideoInfo> videos;

    const QJsonArray entries = object.value("entries"_L1).toArray();
    for(const auto& value : entries) {
        const QJsonObject entry = value.toObject();
        // Channel pages without a tab can nest playlists ("Videos", "Shorts"...)
        if(entry.contains("entries"_L1)) {
            auto nested = parseEntries(entry);
            videos.insert(videos.end(), nested.begin(), nested.end());
            continue;
        }

        VideoInfo info = parseVideo(entry);
        info.streamUrl.clear(); // flat entries carry the page url, not a stream
        if(!isValidVideoId(info.id)) {
            const QString url = jsonString(entry, "url");
            const Link link   = parseLink(url);
            if(link.type == LinkType::Playlist || (link.type == LinkType::Channel && !link.id.isEmpty())) {
                // Playlist and channel search results: rows that open to show their videos
                info.kind       = link.type == LinkType::Playlist ? ItemKind::Playlist : ItemKind::Channel;
                info.id         = link.id;
                info.webpageUrl = url;
                if(info.kind == ItemKind::Channel) {
                    info.channelId = link.id;
                    if(const QJsonValue followers = entry.value("channel_follower_count"_L1); followers.isDouble()) {
                        info.viewCount = static_cast<qint64>(followers.toDouble());
                    }
                }
                if(!info.title.isEmpty()) {
                    videos.push_back(info);
                }
                continue;
            }
            if(link.type != LinkType::Video) {
                continue;
            }
            info.id = link.id;
        }
        if(info.title.isEmpty() || info.title == "[Private video]"_L1 || info.title == "[Deleted video]"_L1) {
            continue;
        }
        info.webpageUrl = watchUrl(info.id);
        videos.push_back(info);
    }

    if(videos.empty() && isValidVideoId(jsonString(object, "id")) && !object.contains("entries"_L1)) {
        VideoInfo info = parseVideo(object);
        info.streamUrl.clear(); // not necessarily the configured audio format
        videos.push_back(info);
    }

    return videos;
}

void applyToTrack(const VideoInfo& info, Track& track, bool splitArtistTitle)
{
    QString title  = info.title;
    QString artist = info.artist;

    if(!info.track.isEmpty() && !artist.isEmpty()) {
        title = info.track;
    }
    else if(!artist.isEmpty() && title.startsWith(artist + " - "_L1, Qt::CaseInsensitive)) {
        title = title.mid(artist.size() + 3).trimmed();
    }
    else if(splitArtistTitle && artist.isEmpty()) {
        const qsizetype sep = title.indexOf(" - "_L1);
        if(sep > 0) {
            artist = title.left(sep).trimmed();
            title  = title.mid(sep + 3).trimmed();
        }
    }
    if(artist.isEmpty()) {
        artist = stripTopic(info.channel);
    }

    if(!title.isEmpty()) {
        track.setTitle(title);
    }
    if(!artist.isEmpty()) {
        track.setArtists({artist});
    }
    if(!info.album.isEmpty()) {
        track.setAlbum(info.album);
    }
    if(info.uploadDate.size() == 8) {
        track.setDate(u"%1-%2-%3"_s.arg(info.uploadDate.left(4), info.uploadDate.mid(4, 2), info.uploadDate.mid(6, 2)));
    }
    if(info.durationMs > 0) {
        track.setDuration(info.durationMs);
    }
    if(!info.codec.isEmpty()) {
        track.setCodec(info.codec);
    }
    if(info.bitrate > 0) {
        track.setBitrate(info.bitrate);
    }
    if(info.sampleRate > 0) {
        track.setSampleRate(info.sampleRate);
    }
    if(info.channels > 0) {
        track.setChannels(info.channels);
    }
    if(!info.id.isEmpty()) {
        track.replaceExtraTag(u"YOUTUBE_ID"_s, info.id);
    }
    if(!info.channel.isEmpty()) {
        track.replaceExtraTag(u"YOUTUBE_CHANNEL"_s, info.channel);
    }
    if(!info.title.isEmpty()) {
        track.replaceExtraTag(u"YOUTUBE_TITLE"_s, info.title);
    }
    if(!info.webpageUrl.isEmpty()) {
        track.setComment(info.webpageUrl);
    }
}

Track trackForVideo(const VideoInfo& info)
{
    Track track{videoTrackPath(info.id)};
    applyToTrack(info, track, config().splitArtistTitle);
    track.setMetadataWasRead(true);
    return track;
}

QStringList baseArgs()
{
    const Config cfg = config();
    QStringList args{u"--no-warnings"_s, u"--no-progress"_s, u"--no-update"_s, u"--encoding"_s, u"utf-8"_s};
    args.append(loginArgs(cfg));
    QStringList extraArgs;
    if(const QString extra = cfg.extraArgs.trimmed(); !extra.isEmpty()) {
        extraArgs = QProcess::splitCommand(extra);
    }
    args.append(jsRuntimeArgs(extraArgs));
    args.append(extraArgs);
    return args;
}

QStringList listArgs(const Link& link)
{
    QStringList args = baseArgs();
    args << u"--flat-playlist"_s << u"-J"_s;
    if(link.type == LinkType::Search) {
        const int count = std::max(link.limit > 0 ? link.limit : config().searchResults, 1);
        const int pos   = std::max(link.pos, 0);
        if(pos > 0) {
            args << u"--playlist-start"_s << QString::number(pos + 1);
        }
        args << u"--playlist-end"_s << QString::number(pos + count);
    }
    else if((link.type == LinkType::Channel || link.type == LinkType::Playlist || link.type == LinkType::Feed)
            && link.limit > 0) {
        // One page of a channel or playlist (the "More" button loads the next)
        const int pos = std::max(link.pos, 0);
        if(pos > 0) {
            args << u"--playlist-start"_s << QString::number(pos + 1);
        }
        args << u"--playlist-end"_s << QString::number(pos + link.limit);
    }
    else if(link.type == LinkType::Channel) {
        // Listing a whole channel pages through every upload (minutes for big channels); use the newest ones
        args << u"--playlist-end"_s << QString::number(ChannelVideoLimit);
    }
    args << u"--"_s << ytdlpTarget(link);
    return args;
}

QStringList resolveArgs(const QString& videoId)
{
    QStringList args = baseArgs();
    QString format   = config().format.trimmed();
    if(format.isEmpty()) {
        format = QString::fromLatin1(DefaultFormat);
    }
    args << u"--no-playlist"_s << u"-f"_s << format << u"-J"_s << u"--"_s << watchUrl(videoId);
    return args;
}

void configureProcess(QProcess& process)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(u"PYTHONUTF8"_s, u"1"_s);
    env.insert(u"PYTHONIOENCODING"_s, u"utf-8"_s);
#ifndef Q_OS_WIN
    // Let yt-dlp find ffmpeg (for MP3/WAV conversion and merging) and other tools installed by Homebrew
    QStringList path = env.value(u"PATH"_s).split(u':', Qt::SkipEmptyParts);
    for(const QString& dir : toolDirs()) {
        if(!path.contains(dir)) {
            path.push_back(dir);
        }
    }
    env.insert(u"PATH"_s, path.join(u':'));
#endif
    process.setProcessEnvironment(env);
    process.setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
#endif
}

QString errorFromOutput(const QByteArray& stderrData)
{
    const QStringList lines = QString::fromUtf8(stderrData).split(u'\n', Qt::SkipEmptyParts);

    QString error;
    for(auto it = lines.crbegin(); it != lines.crend(); ++it) {
        if(it->startsWith("ERROR"_L1)) {
            error = it->trimmed();
            break;
        }
    }
    if(error.isEmpty() && !lines.isEmpty()) {
        error = lines.constLast().trimmed();
    }
    if(isLoginRequiredError(error)) {
        error += QCoreApplication::translate("YouTube", " (Sign in to YouTube in your browser and select it under "
                                                        "Settings > Playback > YouTube.)");
    }
    return error;
}

namespace {
//! At most this many background detail lookups run at once (bursts are what trigger rate limits and bot checks).
//! Playback, searches and opening pages are never held back by this.
constexpr int MaxConcurrentYtdlp = 2;
//! How long background lookups pause after YouTube rate limits or bot-checks us
constexpr qint64 CooldownMs = 10LL * 60 * 1000;

std::mutex& slotMutex()
{
    static std::mutex mutex;
    return mutex;
}
std::condition_variable_any& slotCondition()
{
    static std::condition_variable_any condition;
    return condition;
}
int& slotsInUse()
{
    static int count{0};
    return count;
}
std::atomic<qint64>& cooldownUntil()
{
    static std::atomic<qint64> until{0};
    return until;
}

bool isThrottleError(const QString& error)
{
    return error.contains("HTTP Error 429"_L1, Qt::CaseInsensitive)
        || error.contains("Too Many Requests"_L1, Qt::CaseInsensitive)
        || error.contains("rate-limit"_L1, Qt::CaseInsensitive) || error.contains("rate limit"_L1, Qt::CaseInsensitive)
        || error.contains("not a bot"_L1, Qt::CaseInsensitive);
}

//! Holds one of the yt-dlp slots for its lifetime
class YtdlpSlot
{
public:
    explicit YtdlpSlot(const std::stop_token& token)
    {
        std::unique_lock lock{slotMutex()};
        m_acquired = slotCondition().wait(lock, token, []() { return slotsInUse() < MaxConcurrentYtdlp; });
        if(m_acquired) {
            ++slotsInUse();
        }
    }
    ~YtdlpSlot()
    {
        if(m_acquired) {
            {
                const std::scoped_lock lock{slotMutex()};
                --slotsInUse();
            }
            slotCondition().notify_one();
        }
    }
    YtdlpSlot(const YtdlpSlot&)            = delete;
    YtdlpSlot& operator=(const YtdlpSlot&) = delete;

    [[nodiscard]] bool acquired() const
    {
        return m_acquired;
    }

private:
    bool m_acquired{false};
};
} // namespace

bool youtubeCoolingDown()
{
    return QDateTime::currentMSecsSinceEpoch() < cooldownUntil().load();
}

RunResult runYtdlp(const QStringList& args, int timeoutMs, const std::stop_token& token)
{
    RunResult result;

    const QString program = ytdlpExecutable();

    QProcess process;
    configureProcess(process);
    process.start(program, args, QIODevice::ReadOnly);
    if(!process.waitForStarted(15000)) {
        result.error = QCoreApplication::translate("YouTube", "Could not run yt-dlp (%1): %2")
                           .arg(QDir::toNativeSeparators(program), process.errorString());
        qCWarning(YOUTUBE) << result.error;
        return result;
    }

    QElapsedTimer timer;
    timer.start();

    QByteArray output;
    QByteArray errors;
    while(!process.waitForFinished(100)) {
        output += process.readAllStandardOutput();
        errors += process.readAllStandardError();
        if(process.state() == QProcess::NotRunning) {
            break;
        }
        if(token.stop_requested()) {
            process.kill();
            process.waitForFinished(2000);
            result.error = QCoreApplication::translate("YouTube", "Cancelled");
            return result;
        }
        if(timer.elapsed() > timeoutMs) {
            process.kill();
            process.waitForFinished(2000);
            result.error = QCoreApplication::translate("YouTube", "yt-dlp timed out");
            qCWarning(YOUTUBE) << result.error;
            return result;
        }
    }
    output += process.readAllStandardOutput();
    errors += process.readAllStandardError();

    if(process.exitStatus() != QProcess::NormalExit || (process.exitCode() != 0 && output.trimmed().isEmpty())) {
        result.error = errorFromOutput(errors);
        if(isThrottleError(result.error)) {
            cooldownUntil().store(QDateTime::currentMSecsSinceEpoch() + CooldownMs);
            qCWarning(YOUTUBE) << "YouTube is rate limiting; pausing background lookups for 10 minutes";
        }
        if(result.error.isEmpty()) {
            result.error = QCoreApplication::translate("YouTube", "yt-dlp failed (exit code %1)").arg(process.exitCode());
        }
        qCWarning(YOUTUBE) << "yt-dlp failed:" << result.error;
        return result;
    }

    result.ok     = true;
    result.output = output;
    return result;
}

ListResult listVideos(const Link& link, const std::stop_token& token)
{
    ListResult list;
    if(!link.isValid()) {
        list.error = QCoreApplication::translate("YouTube", "Not a YouTube link");
        return list;
    }

    if(link.type == LinkType::Search && isMusicSearch(link.searchType)) {
        return musicSearch(link, token);
    }
    if(link.type == LinkType::Artist) {
        return musicArtist(link.id, token);
    }

    const RunResult result = runYtdlp(listArgs(link), ListTimeoutMs, token);
    if(!result.ok) {
        // YouTube Music artist channels ("Artist - Topic") have no videos tab: show the artist page instead
        if(link.type == LinkType::Channel && !link.id.isEmpty()
           && result.error.contains("does not have a videos tab"_L1, Qt::CaseInsensitive)) {
            return musicArtist(link.id, token);
        }
        list.error = result.error;
        return list;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(result.output, &parseError);
    if(!doc.isObject()) {
        list.error = QCoreApplication::translate("YouTube", "Unexpected yt-dlp output: %1").arg(parseError.errorString());
        return list;
    }

    const QJsonObject object = doc.object();
    list.videos              = parseEntries(object);

    if(link.type == LinkType::Search) {
        list.title = link.query;
    }
    else if(link.type == LinkType::Channel) {
        list.title = stripTopic(jsonString(object, "channel"));
        if(list.title.isEmpty()) {
            list.title = jsonString(object, "uploader");
        }
    }
    if(list.title.isEmpty()) {
        list.title = jsonString(object, "title");
    }
    if(list.title.endsWith(" - Videos"_L1)) {
        list.title.chop(9);
    }
    // YouTube Music albums are playlists titled "Album - Name": tag their tracks with the album and artist
    for(const QLatin1String prefix : {"Album - "_L1, "EP - "_L1, "Single - "_L1}) {
        if(link.type == LinkType::Playlist && list.title.startsWith(prefix)) {
            list.title = list.title.mid(prefix.size());
            for(VideoInfo& video : list.videos) {
                if(video.album.isEmpty()) {
                    video.album = list.title;
                }
                if(video.artist.isEmpty()) {
                    video.artist = stripTopic(video.channel);
                }
            }
            break;
        }
    }

    for(const VideoInfo& video : list.videos) {
        // Flat entries have metadata but no stream; keep any fuller entry already cached
        if(!cachedVideo(video.id)) {
            cacheVideo(video);
        }
    }

    return list;
}

Link linkForItem(const VideoInfo& item)
{
    switch(item.kind) {
        case ItemKind::Playlist:
        case ItemKind::Album:
            return {.type = LinkType::Playlist, .id = item.id};
        case ItemKind::Channel:
            return {.type = LinkType::Channel, .id = item.id};
        case ItemKind::Artist:
            return {.type = LinkType::Artist, .id = item.id};
        case ItemKind::Video:
            break;
    }
    return {.type = LinkType::Video, .id = item.id};
}

std::vector<VideoInfo> fetchDetails(const QStringList& videoIds, const std::stop_token& token)
{
    std::vector<VideoInfo> videos;
    if(videoIds.isEmpty() || token.stop_requested() || youtubeCoolingDown()) {
        return videos;
    }

    QStringList args = baseArgs();
    // Background lookups: space out the requests so loading details does not look like a burst of bot traffic
    args << u"--sleep-requests"_s << u"0.75"_s;
    QString format   = config().format.trimmed();
    if(format.isEmpty()) {
        format = QString::fromLatin1(DefaultFormat);
    }
    // -j prints one JSON object per video; --ignore-errors skips videos that fail instead of stopping
    args << u"--no-playlist"_s << u"--ignore-errors"_s << u"-f"_s << format << u"-j"_s << u"--"_s;
    for(const QString& id : videoIds) {
        args << watchUrl(id);
    }

    const YtdlpSlot slot{token};
    if(!slot.acquired()) {
        return videos;
    }
    const RunResult result = runYtdlp(args, ResolveTimeoutMs * static_cast<int>(videoIds.size()), token);
    if(!result.ok) {
        qCWarning(YOUTUBE) << "Could not load details:" << result.error;
        return videos;
    }

    for(const QByteArray& line : result.output.split('\n')) {
        const QJsonDocument doc = QJsonDocument::fromJson(line.trimmed());
        if(!doc.isObject()) {
            continue;
        }
        VideoInfo info = parseVideo(doc.object());
        if(!isValidVideoId(info.id)) {
            continue;
        }
        info.detailsLoaded = true;
        cacheVideo(info); // includes a fresh audio stream, so playing it starts straight away
        videos.push_back(info);
    }
    return videos;
}

std::optional<VideoInfo> cachedVideo(const QString& videoId)
{
    const std::scoped_lock lock{cacheMutex()};
    const auto it = cacheStore().constFind(videoId);
    if(it == cacheStore().cend()) {
        return {};
    }
    return it.value();
}

void cacheVideo(const VideoInfo& info)
{
    if(info.id.isEmpty()) {
        return;
    }
    const std::scoped_lock lock{cacheMutex()};
    cacheStore().insert(info.id, info);
}

std::optional<VideoInfo> resolveVideo(const QString& videoId, bool forceRefresh, const std::stop_token& token,
                                      QString* error)
{
    if(!forceRefresh) {
        if(auto cached = cachedVideo(videoId); cached && !cached->streamUrl.isEmpty()) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if(cached->isLive || cached->expiresAtMs - now > StreamExpiryMarginMs) {
                return cached;
            }
        }
    }

    qCDebug(YOUTUBE) << "Resolving" << videoId;
    const RunResult result = runYtdlp(resolveArgs(videoId), ResolveTimeoutMs, token);
    if(!result.ok) {
        if(error) {
            *error = result.error;
        }
        return {};
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(result.output, &parseError);
    if(!doc.isObject()) {
        if(error) {
            *error = QCoreApplication::translate("YouTube", "Unexpected yt-dlp output: %1").arg(parseError.errorString());
        }
        return {};
    }

    VideoInfo info = parseVideo(doc.object());
    if(info.id.isEmpty()) {
        info.id = videoId;
    }
    if(info.streamUrl.isEmpty()) {
        if(error) {
            *error = QCoreApplication::translate("YouTube", "No playable audio stream found");
        }
        return {};
    }

    cacheVideo(info);
    return info;
}

QString resolveVideoStream(const QString& videoId, const std::stop_token& token, QString* error, bool compatible)
{
    struct CachedStream
    {
        QString url;
        qint64 expiresAtMs{0};
    };
    static std::mutex mutex;
    static QHash<QString, CachedStream> cache;

    QString quality = config().videoStreamQuality.trimmed();
    if(quality.isEmpty()) {
        quality = QString::fromLatin1(DefaultVideoStreamQuality);
    }
    const QString key = videoId + u'@' + quality + (compatible ? u"/compat"_s : QString{});
    {
        const std::scoped_lock lock{mutex};
        if(const auto it = cache.constFind(key);
           it != cache.cend() && it->expiresAtMs - QDateTime::currentMSecsSinceEpoch() > StreamExpiryMarginMs) {
            return it->url;
        }
    }

    // Prefer H.264 video-only streams (decoded by every platform's video backend); the audio comes from fooyin
    QString format;
    if(compatible) {
        // Single-file MP4 (H.264 + AAC): the most widely playable YouTube format
        format = u"18/best[ext=mp4][vcodec^=avc1]/best[ext=mp4]/best"_s;
    }
    else if(quality == "best"_L1) {
        format = u"bestvideo[vcodec^=avc1]/bestvideo/best"_s;
    }
    else {
        format = u"bestvideo[height<=%1][vcodec^=avc1]/bestvideo[height<=%1]/best[height<=%1]/best"_s.arg(quality);
    }

    QStringList args = baseArgs();
    args << u"--no-playlist"_s << u"-f"_s << format << u"-g"_s << u"--"_s << watchUrl(videoId);
    const RunResult result = runYtdlp(args, ResolveTimeoutMs, token);
    if(!result.ok) {
        if(error) {
            *error = result.error;
        }
        return {};
    }

    const QString url = QString::fromUtf8(result.output).split(u'\n', Qt::SkipEmptyParts).value(0).trimmed();
    if(url.isEmpty()) {
        if(error) {
            *error = QCoreApplication::translate("YouTube", "No video stream found");
        }
        return {};
    }

    const std::scoped_lock lock{mutex};
    cache.insert(key, {.url = url, .expiresAtMs = streamExpiry(url)});
    return url;
}


std::vector<SubtitleTrack> fetchSubtitleTracks(const QString& videoId, const std::stop_token& token, QString* error)
{
    std::vector<SubtitleTrack> tracks;

    QStringList args = baseArgs();
    args << u"--no-playlist"_s << u"--skip-download"_s << u"-J"_s << u"--"_s << watchUrl(videoId);
    const RunResult result = runYtdlp(args, ResolveTimeoutMs, token);
    if(!result.ok) {
        if(error) {
            *error = result.error;
        }
        return tracks;
    }

    const QJsonObject object = QJsonDocument::fromJson(result.output).object();
    const auto addTracks     = [&tracks](const QJsonObject& languages, bool automatic) {
        for(auto it = languages.constBegin(); it != languages.constEnd(); ++it) {
            const QString language = it.key();
            if(language == "live_chat"_L1) {
                continue;
            }
            for(const auto& value : it.value().toArray()) {
                const QJsonObject format = value.toObject();
                if(format.value("ext"_L1).toString() == "vtt"_L1) {
                    QString name = format.value("name"_L1).toString();
                    if(name.isEmpty()) {
                        name = language;
                    }
                    tracks.push_back({.language  = language,
                                      .name      = name,
                                      .url       = format.value("url"_L1).toString(),
                                      .automatic = automatic});
                    break;
                }
            }
        }
    };
    addTracks(object.value("subtitles"_L1).toObject(), false);

    // Auto captions are offered machine-translated into every language: keep only the spoken language ("-orig")
    const QJsonObject automatic = object.value("automatic_captions"_L1).toObject();
    QJsonObject original;
    for(auto it = automatic.constBegin(); it != automatic.constEnd(); ++it) {
        if(it.key().endsWith("-orig"_L1)) {
            original.insert(it.key().chopped(5), it.value());
        }
    }
    addTracks(original.isEmpty() ? automatic : original, true);
    return tracks;
}

std::vector<SubtitleCue> parseWebVtt(const QByteArray& data)
{
    std::vector<SubtitleCue> cues;

    static const QRegularExpression timing{
        uR"((?:(\d+):)?(\d{2}):(\d{2})[.,](\d{3})\s+-->\s+(?:(\d+):)?(\d{2}):(\d{2})[.,](\d{3}))"_s};
    static const QRegularExpression tags{uR"(<[^>]*>)"_s};

    const auto toMs = [](const QRegularExpressionMatch& match, int first) {
        return (match.captured(first).toLongLong() * 3600 + match.captured(first + 1).toLongLong() * 60
                + match.captured(first + 2).toLongLong())
                 * 1000
             + match.captured(first + 3).toLongLong();
    };

    const QStringList lines = QString::fromUtf8(data).split(u'\n');
    QString previous;
    for(qsizetype i{0}; i < lines.size(); ++i) {
        const auto match = timing.match(lines.at(i));
        if(!match.hasMatch()) {
            continue;
        }
        SubtitleCue cue{.startMs = toMs(match, 1), .endMs = toMs(match, 5), .text = {}};
        QStringList text;
        for(++i; i < lines.size() && !lines.at(i).trimmed().isEmpty(); ++i) {
            QString line = lines.at(i);
            line.remove(tags);
            line = line.trimmed();
            line.replace("&amp;"_L1, "&"_L1).replace("&lt;"_L1, "<"_L1).replace("&gt;"_L1, ">"_L1).replace(
                "&nbsp;"_L1, " "_L1);
            // Auto captions repeat the previous line above the new one: keep each line once
            if(!line.isEmpty() && line != previous && !text.contains(line)) {
                text.push_back(line);
            }
        }
        if(text.isEmpty()) {
            continue;
        }
        previous = text.constLast();
        cue.text = text.join(u'\n');
        cues.push_back(cue);
    }
    return cues;
}

} // namespace Fooyin::YouTube
