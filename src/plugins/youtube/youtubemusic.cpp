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

#include "youtubemusic.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <memory>

Q_DECLARE_LOGGING_CATEGORY(YOUTUBE)

using namespace Qt::StringLiterals;

namespace {
using Fooyin::YouTube::ItemKind;
using Fooyin::YouTube::SearchType;
using Fooyin::YouTube::VideoInfo;

// The YouTube Music web client (the same API music.youtube.com itself uses)
constexpr auto ClientVersion   = "1.20241127.01.00";
constexpr int RequestTimeoutMs = 30 * 1000;

QString translate(const char* text)
{
    return QCoreApplication::translate("YouTube", text);
}

QJsonObject post(const QString& endpoint, QJsonObject body, const std::stop_token& token, QString* error)
{
    const QJsonObject client{{u"clientName"_s, u"WEB_REMIX"_s},
                             {u"clientVersion"_s, QString::fromLatin1(ClientVersion)},
                             {u"hl"_s, u"en"_s}};
    body.insert(u"context"_s, QJsonObject{{u"client"_s, client}});

    QNetworkAccessManager manager;
    QNetworkRequest request{QUrl{u"https://music.youtube.com/youtubei/v1/%1?prettyPrint=false"_s.arg(endpoint)}};
    request.setHeader(QNetworkRequest::ContentTypeHeader, u"application/json"_s);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      u"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                      "Chrome/131.0.0.0 Safari/537.36"_s);
    request.setRawHeader("Origin", "https://music.youtube.com");
    request.setRawHeader("Referer", "https://music.youtube.com/");
    request.setTransferTimeout(RequestTimeoutMs);

    const std::unique_ptr<QNetworkReply> reply{
        manager.post(request, QJsonDocument{body}.toJson(QJsonDocument::Compact))};

    QEventLoop loop;
    QObject::connect(reply.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer poll;
    poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&reply, &token]() {
        if(token.stop_requested()) {
            reply->abort();
        }
    });
    poll.start();
    if(!reply->isFinished()) {
        loop.exec();
    }

    if(token.stop_requested()) {
        *error = translate("Cancelled");
        return {};
    }
    if(reply->error() != QNetworkReply::NoError) {
        *error = translate("YouTube Music: %1").arg(reply->errorString());
        qCWarning(YOUTUBE) << "YouTube Music request failed:" << reply->errorString();
        return {};
    }
    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    if(!doc.isObject()) {
        *error = translate("YouTube Music sent an unexpected reply");
        return {};
    }
    return doc.object();
}

void findAll(const QJsonValue& value, QLatin1String key, QList<QJsonValue>& out)
{
    if(value.isObject()) {
        const QJsonObject object = value.toObject();
        for(auto it = object.begin(); it != object.end(); ++it) {
            if(it.key() == key) {
                out.push_back(it.value());
            }
            findAll(it.value(), key, out);
        }
    }
    else if(value.isArray()) {
        for(const auto& child : value.toArray()) {
            findAll(child, key, out);
        }
    }
}

QList<QJsonValue> findAll(const QJsonValue& value, QLatin1String key)
{
    QList<QJsonValue> out;
    findAll(value, key, out);
    return out;
}

QJsonValue findFirst(const QJsonValue& value, QLatin1String key)
{
    if(value.isObject()) {
        const QJsonObject object = value.toObject();
        if(const auto it = object.constFind(key); it != object.constEnd()) {
            return it.value();
        }
        for(auto it = object.begin(); it != object.end(); ++it) {
            if(const QJsonValue found = findFirst(it.value(), key); !found.isUndefined()) {
                return found;
            }
        }
    }
    else if(value.isArray()) {
        for(const auto& child : value.toArray()) {
            if(const QJsonValue found = findFirst(child, key); !found.isUndefined()) {
                return found;
            }
        }
    }
    return QJsonValue::Undefined;
}

QJsonArray runsOf(const QJsonValue& text)
{
    return text.toObject().value("runs"_L1).toArray();
}

QString runsText(const QJsonValue& text)
{
    QString result;
    for(const auto& run : runsOf(text)) {
        result += run.toObject().value("text"_L1).toString();
    }
    return result.trimmed();
}

QString browseIdIn(const QJsonValue& value)
{
    return findFirst(value, "browseId"_L1).toString();
}

QString thumbnailOf(const QJsonObject& item)
{
    const QJsonArray thumbs = findFirst(item.value("thumbnail"_L1), "thumbnails"_L1).toArray();
    if(thumbs.isEmpty()) {
        const QJsonArray rendererThumbs
            = findFirst(item.value("thumbnailRenderer"_L1), "thumbnails"_L1).toArray();
        return rendererThumbs.isEmpty() ? QString{}
                                        : rendererThumbs.last().toObject().value("url"_L1).toString();
    }
    return thumbs.last().toObject().value("url"_L1).toString();
}

//! The album's or playlist's own playlist id (not a radio/mix built from it)
QString playlistIdOf(const QJsonObject& item)
{
    for(const auto& value : findAll(item, "playlistId"_L1)) {
        const QString id = value.toString();
        if(!id.isEmpty() && !id.startsWith("RD"_L1)) {
            return id;
        }
    }
    return {};
}

qint64 parseCount(const QString& text)
{
    static const QRegularExpression pattern{uR"(^([\d.,]+)\s*([KMB]?))"_s};
    const auto match = pattern.match(text.trimmed());
    if(!match.hasMatch()) {
        return -1;
    }
    QString number = match.captured(1);
    number.remove(u',');
    bool ok{false};
    double value = number.toDouble(&ok);
    if(!ok) {
        return -1;
    }
    const QString suffix = match.captured(2);
    if(suffix == "K"_L1) {
        value *= 1e3;
    }
    else if(suffix == "M"_L1) {
        value *= 1e6;
    }
    else if(suffix == "B"_L1) {
        value *= 1e9;
    }
    return static_cast<qint64>(value);
}

//! What the subtitle runs of a result say: "Daft Punk • Discovery • 3:47", "Album • Daft Punk • 2001"...
struct Details
{
    QStringList artists;
    QString artistId;
    QString album;
    QString albumId;
    uint64_t durationMs{0};
    qint64 count{-1};
    QString countText;
    QString year;
    QString label;
    //! Text without a link that isn't anything else (e.g. a playlist's author)
    QString other;
};

void classify(const QJsonArray& runs, Details& details)
{
    static const QRegularExpression durationPattern{uR"(^(?:(\d+):)?(\d+):(\d\d)$)"_s};
    static const QRegularExpression yearPattern{uR"(^\d{4}$)"_s};
    static const QSet<QString> labels{u"Song"_s,     u"Video"_s,   u"Album"_s,   u"Single"_s,
                                      u"EP"_s,       u"Artist"_s,  u"Playlist"_s, u"Episode"_s,
                                      u"Podcast"_s,  u"Profile"_s, u"Station"_s};

    for(const auto& value : runs) {
        const QJsonObject run = value.toObject();
        const QString text    = run.value("text"_L1).toString().trimmed();
        if(text.isEmpty() || text == u"•"_s || text == "&"_L1 || text == ","_L1) {
            continue;
        }
        const QString browseId = browseIdIn(run.value("navigationEndpoint"_L1));
        if(browseId.startsWith("UC"_L1)) {
            details.artists.push_back(text);
            if(details.artistId.isEmpty()) {
                details.artistId = browseId;
            }
            continue;
        }
        if(browseId.startsWith("MPREb"_L1)) {
            details.album   = text;
            details.albumId = browseId;
            continue;
        }
        if(const auto match = durationPattern.match(text); match.hasMatch()) {
            const qint64 seconds
                = (match.captured(1).toLongLong() * 3600) + (match.captured(2).toLongLong() * 60) + match.captured(3).toLongLong();
            details.durationMs = static_cast<uint64_t>(seconds) * 1000;
            continue;
        }
        if(text.endsWith(" plays"_L1) || text.endsWith(" views"_L1) || text.endsWith(" audience"_L1)
           || text.endsWith(" subscribers"_L1) || text.endsWith(" listeners"_L1)) {
            details.count     = parseCount(text);
            details.countText = text;
            continue;
        }
        if(yearPattern.match(text).hasMatch()) {
            details.year = text;
            continue;
        }
        if(labels.contains(text)) {
            details.label = text;
            continue;
        }
        if(details.other.isEmpty()) {
            details.other = text;
        }
    }
}

QString artistText(const Details& details)
{
    return details.artists.isEmpty() ? details.other : details.artists.join(", "_L1);
}

void fillAlbum(VideoInfo& info, const QString& browseId, const QJsonObject& item, const Details& details)
{
    info.kind = ItemKind::Album;
    // The album's playlist (OLAK5uy_...) when known; yt-dlp also understands the album page id
    info.id         = playlistIdOf(item);
    info.albumId    = browseId;
    info.album      = info.title;
    info.artist     = artistText(details);
    info.channel    = info.artist;
    info.channelId  = details.artistId;
    info.uploadDate = details.year;
    info.categories = details.label.isEmpty() ? translate("Album") : details.label;
    info.webpageUrl = u"https://music.youtube.com/browse/"_s + browseId;
    if(info.id.isEmpty()) {
        info.id = browseId;
    }
}

void fillPlaylist(VideoInfo& info, const QString& playlistId, const Details& details)
{
    info.kind       = ItemKind::Playlist;
    info.id         = playlistId;
    info.channel    = artistText(details);
    info.channelId  = details.artistId;
    info.viewCount  = details.count;
    info.categories = translate("Playlist");
    info.webpageUrl = u"https://www.youtube.com/playlist?list="_s + playlistId;
}

//! A row of a search result list or an artist's songs (musicResponsiveListItemRenderer)
std::optional<VideoInfo> parseListItem(const QJsonObject& item)
{
    const QJsonArray flex = item.value("flexColumns"_L1).toArray();
    if(flex.isEmpty()) {
        return {};
    }
    const auto column = [&flex](qsizetype index) {
        return flex.at(index)
            .toObject()
            .value("musicResponsiveListItemFlexColumnRenderer"_L1)
            .toObject()
            .value("text"_L1);
    };

    VideoInfo info;
    info.title     = runsText(column(0));
    info.thumbnail = thumbnailOf(item);
    if(info.title.isEmpty()) {
        return {};
    }

    Details details;
    for(qsizetype i{1}; i < flex.size(); ++i) {
        classify(runsOf(column(i)), details);
    }
    for(const auto& fixed : item.value("fixedColumns"_L1).toArray()) {
        classify(runsOf(fixed.toObject().value("musicResponsiveListItemFixedColumnRenderer"_L1).toObject().value(
                     "text"_L1)),
                 details);
    }

    QString videoId = findFirst(column(0), "videoId"_L1).toString();
    if(videoId.isEmpty()) {
        videoId = item.value("playlistItemData"_L1).toObject().value("videoId"_L1).toString();
    }
    const QString browseId = browseIdIn(item.value("navigationEndpoint"_L1));

    if(browseId.isEmpty() && Fooyin::YouTube::isValidVideoId(videoId)) {
        info.kind       = ItemKind::Video;
        info.id         = videoId;
        info.track      = info.title;
        info.artist     = artistText(details);
        info.channel    = info.artist;
        info.channelId  = details.artistId;
        info.album      = details.album;
        info.albumId    = details.albumId;
        info.durationMs = details.durationMs;
        info.viewCount  = details.count;
        info.categories = details.label;
        info.uploadDate = details.year;
        info.webpageUrl = Fooyin::YouTube::watchUrl(videoId);
        return info;
    }
    if(browseId.startsWith("MPREb"_L1)) {
        fillAlbum(info, browseId, item, details);
        return info;
    }
    if(browseId.startsWith("UC"_L1)) {
        info.kind        = ItemKind::Artist;
        info.id          = browseId;
        info.channel     = info.title;
        info.channelId   = browseId;
        info.viewCount   = details.count;
        info.description = details.countText;
        info.categories  = translate("Artist");
        info.webpageUrl  = u"https://music.youtube.com/channel/"_s + browseId;
        return info;
    }
    if(browseId.startsWith("VL"_L1)) {
        QString playlistId = playlistIdOf(item);
        if(playlistId.isEmpty()) {
            playlistId = browseId.mid(2);
        }
        fillPlaylist(info, playlistId, details);
        return info;
    }
    return {};
}

//! An album, single or playlist tile of an artist page (musicTwoRowItemRenderer)
std::optional<VideoInfo> parseTwoRowItem(const QJsonObject& item)
{
    VideoInfo info;
    info.title     = runsText(item.value("title"_L1));
    info.thumbnail = thumbnailOf(item);
    if(info.title.isEmpty()) {
        return {};
    }

    Details details;
    classify(runsOf(item.value("subtitle"_L1)), details);

    QString browseId = browseIdIn(item.value("navigationEndpoint"_L1));
    if(browseId.isEmpty()) {
        browseId = browseIdIn(item.value("title"_L1));
    }
    if(browseId.startsWith("MPREb"_L1)) {
        fillAlbum(info, browseId, item, details);
        return info;
    }
    if(browseId.startsWith("VL"_L1)) {
        fillPlaylist(info, browseId.mid(2), details);
        return info;
    }
    return {};
}

QString searchParams(SearchType type)
{
    // YouTube Music's own search filters
    switch(type) {
        case SearchType::Songs:
            return u"EgWKAQIIAWoKEAkQBRAKEAMQBA=="_s;
        case SearchType::Albums:
            return u"EgWKAQIYAWoKEAkQAxAEEAkQBQ=="_s;
        case SearchType::Artists:
            return u"EgWKAQIgAWoKEAkQAxAEEAkQBQ=="_s;
        case SearchType::MusicPlaylists:
            return u"EgeKAQQoAEABagoQAxAEEAoQCRAF"_s;
        case SearchType::Videos:
        case SearchType::Playlists:
        case SearchType::Channels:
            break;
    }
    return {};
}

void cacheSongs(const std::vector<VideoInfo>& items)
{
    for(const VideoInfo& item : items) {
        if(item.kind == ItemKind::Video && !Fooyin::YouTube::cachedVideo(item.id)) {
            Fooyin::YouTube::cacheVideo(item);
        }
    }
}
} // namespace

namespace Fooyin::YouTube {
ListResult musicSearch(const Link& link, const std::stop_token& token)
{
    ListResult list;
    list.title = link.query;

    QJsonObject body;
    if(!link.continuation.isEmpty()) {
        body.insert(u"continuation"_s, link.continuation);
    }
    else {
        body.insert(u"query"_s, link.query);
        body.insert(u"params"_s, searchParams(link.searchType));
    }

    // YouTube Music sends 20 results per page: fetch pages until there are as many as asked for
    const auto wanted = static_cast<size_t>(std::max(link.limit, 1));
    while(true) {
        QString error;
        const QJsonObject response = post(u"search"_s, body, token, &error);
        if(!error.isEmpty()) {
            if(list.videos.empty()) {
                list.error = error;
            }
            break;
        }

        for(const auto& value : findAll(response, "musicResponsiveListItemRenderer"_L1)) {
            if(auto info = parseListItem(value.toObject())) {
                list.videos.push_back(*info);
            }
        }
        list.continuation
            = findFirst(response, "nextContinuationData"_L1).toObject().value("continuation"_L1).toString();
        if(list.continuation.isEmpty() || list.videos.size() >= wanted || token.stop_requested()) {
            break;
        }
        body = QJsonObject{{u"continuation"_s, list.continuation}};
    }

    cacheSongs(list.videos);
    return list;
}

ListResult musicArtist(const QString& channelId, const std::stop_token& token)
{
    ListResult list;

    const QJsonObject response = post(u"browse"_s, QJsonObject{{u"browseId"_s, channelId}}, token, &list.error);
    if(!list.error.isEmpty()) {
        return list;
    }

    const QString name = runsText(findFirst(response.value("header"_L1), "title"_L1));
    list.title         = name;

    const QJsonValue contents = response.value("contents"_L1);
    std::vector<VideoInfo> songs;
    std::vector<VideoInfo> playlists;
    std::vector<VideoInfo> albums;
    QSet<QString> seen;

    const auto addPlaylistRow = [&](const QString& browseId, const QString& title) {
        if(!browseId.startsWith("VL"_L1) || seen.contains(browseId)) {
            return;
        }
        seen.insert(browseId);
        VideoInfo row;
        row.title = title;
        Details details;
        details.artists  = {name};
        details.artistId = channelId;
        fillPlaylist(row, browseId.mid(2), details);
        playlists.push_back(row);
    };

    // "Top songs", and the playlist with all of the artist's songs
    const QList<QJsonValue> shelves = findAll(contents, "musicShelfRenderer"_L1);
    if(!shelves.isEmpty()) {
        const QJsonObject shelf = shelves.constFirst().toObject();
        for(const auto& value : findAll(shelf.value("contents"_L1), "musicResponsiveListItemRenderer"_L1)) {
            if(auto info = parseListItem(value.toObject()); info && info->kind == ItemKind::Video) {
                if(info->artist.isEmpty()) {
                    info->artist  = name;
                    info->channel = name;
                }
                if(info->channelId.isEmpty()) {
                    info->channelId = channelId;
                }
                songs.push_back(*info);
            }
        }
        QString more = browseIdIn(shelf.value("bottomEndpoint"_L1));
        if(more.isEmpty()) {
            more = browseIdIn(shelf.value("title"_L1));
        }
        addPlaylistRow(more, translate("All songs by %1").arg(name));
    }

    // Albums, singles & EPs (their full lists when the carousel links to one), and the artist's videos
    for(const auto& value : findAll(contents, "musicCarouselShelfRenderer"_L1)) {
        const QJsonObject carousel = value.toObject();
        const QJsonValue header
            = carousel.value("header"_L1).toObject().value("musicCarouselShelfBasicHeaderRenderer"_L1);
        const QString title    = runsText(header.toObject().value("title"_L1));
        const QJsonObject more = findFirst(header.toObject().value("title"_L1), "browseEndpoint"_L1).toObject();
        const QString moreId   = more.value("browseId"_L1).toString();

        if(moreId.startsWith("VL"_L1)) {
            addPlaylistRow(moreId, u"%1: %2"_s.arg(name, title));
            continue;
        }

        QList<QJsonValue> items;
        if(moreId.startsWith("MPAD"_L1)) {
            QJsonObject body{{u"browseId"_s, moreId}};
            if(const QString params = more.value("params"_L1).toString(); !params.isEmpty()) {
                body.insert(u"params"_s, QUrl::fromPercentEncoding(params.toLatin1()));
            }
            QString error;
            const QJsonObject discography = post(u"browse"_s, body, token, &error);
            if(token.stop_requested()) {
                list.error = translate("Cancelled");
                return list;
            }
            if(error.isEmpty()) {
                items = findAll(discography, "musicTwoRowItemRenderer"_L1);
            }
        }
        if(items.isEmpty()) {
            items = findAll(carousel.value("contents"_L1), "musicTwoRowItemRenderer"_L1);
        }

        for(const auto& itemValue : std::as_const(items)) {
            auto info = parseTwoRowItem(itemValue.toObject());
            if(!info || info->kind != ItemKind::Album || seen.contains(info->id)) {
                continue;
            }
            seen.insert(info->id);
            if(info->artist.isEmpty()) {
                info->artist  = name;
                info->channel = name;
            }
            if(info->channelId.isEmpty()) {
                info->channelId = channelId;
            }
            albums.push_back(*info);
        }
    }

    list.videos = std::move(songs);
    list.videos.insert(list.videos.end(), playlists.begin(), playlists.end());
    list.videos.insert(list.videos.end(), albums.begin(), albums.end());
    if(list.videos.empty()) {
        list.error = translate("Nothing found on this artist's page");
    }

    cacheSongs(list.videos);
    return list;
}
} // namespace Fooyin::YouTube
