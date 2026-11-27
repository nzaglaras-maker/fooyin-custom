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

#include "youtubeinput.h"

#include "youtubeutils.h"

#include <QCoreApplication>
#include <QLoggingCategory>

Q_DECLARE_LOGGING_CATEGORY(YOUTUBE)

using namespace Qt::StringLiterals;

namespace Fooyin::YouTube {
QStringList youtubeSchemes()
{
    return {u"fy+https"_s, u"fy+http"_s, u"fy+playlist"_s, u"fy+channel"_s, u"fy+search"_s};
}

YouTubeDecoder::YouTubeDecoder(std::weak_ptr<AudioLoader> audioLoader)
    : m_audioLoader{std::move(audioLoader)}
{ }

YouTubeDecoder::~YouTubeDecoder() = default;

QStringList YouTubeDecoder::extensions() const
{
    return {};
}

QStringList YouTubeDecoder::supportedSchemes() const
{
    return youtubeSchemes();
}

bool YouTubeDecoder::supportsRemoteSources() const
{
    // Also offered plain https://www.youtube.com/watch?v=... links; init() rejects anything else
    return true;
}

bool YouTubeDecoder::needsMoreInput() const
{
    return m_inner.decoder && m_inner.decoder->needsMoreInput();
}

bool YouTubeDecoder::isSeekable() const
{
    return m_inner.decoder && m_inner.decoder->isSeekable();
}

int YouTubeDecoder::playbackPrebufferMs() const
{
    return m_inner.decoder ? m_inner.decoder->playbackPrebufferMs() : 0;
}

QStringList YouTubeDecoder::takeWarnings()
{
    QStringList warnings = std::exchange(m_warnings, {});
    if(m_inner.decoder) {
        warnings.append(m_inner.decoder->takeWarnings());
    }
    return warnings;
}

bool YouTubeDecoder::trackHasChanged() const
{
    return m_trackChanged;
}

Track YouTubeDecoder::changedTrack() const
{
    return m_track;
}

int YouTubeDecoder::bitrate() const
{
    return m_inner.decoder ? m_inner.decoder->bitrate() : 0;
}

std::optional<AudioFormat> YouTubeDecoder::init(const AudioSource& source, const Track& track, DecoderOptions options)
{
    stop();

    const QString path = source.filepath.isEmpty() ? track.filepath() : source.filepath;
    const Link link    = parseLink(path);
    if(!link.isValid()) {
        return {};
    }
    if(link.type != LinkType::Video) {
        const QString message = QCoreApplication::translate(
                                    "YouTube", "%1 is not a single video. Use \"Expand YouTube links\" on it first.")
                                    .arg(describeLink(link));
        qCWarning(YOUTUBE) << message;
        m_warnings.append(message);
        return {};
    }

    const auto loader = m_audioLoader.lock();
    if(!loader) {
        return {};
    }

    // Stream URLs expire after a few hours, so always resolve when playback starts (re-using a fresh one)
    for(const bool forceRefresh : {false, true}) {
        QString error;
        const auto info = resolveVideo(link.id, forceRefresh, abortToken(), &error);
        if(!info) {
            if(!error.isEmpty()) {
                m_warnings.append(QCoreApplication::translate("YouTube", "YouTube: %1").arg(error));
            }
            return {};
        }

        Track streamTrack{track};
        streamTrack.setFilePath(info->streamUrl);
        if(streamTrack.duration() == 0 && info->durationMs > 0) {
            streamTrack.setDuration(info->durationMs);
        }

        m_inner = loader->loadDecoderForTrack(streamTrack, options, playbackHints());
        if(m_inner.decoder && m_inner.format) {
            qCInfo(YOUTUBE) << "Playing" << link.id << "via" << m_inner.name << (info->codec.isEmpty() ? u""_s : info->codec);

            // Fill in details for links that were added without metadata (e.g. imported foo_youtube items)
            m_track = track;
            if(track.title().isEmpty() || track.duration() == 0 || !track.hasExtraTag(u"YOUTUBE_ID"_s)) {
                applyToTrack(*info, m_track, config().splitArtistTitle);
                m_trackChanged = true;
            }
            return m_inner.format;
        }

        m_inner = {};
        qCInfo(YOUTUBE) << "Could not open stream for" << link.id << (forceRefresh ? "" : "- re-resolving");
        if(abortToken().stop_requested()) {
            break;
        }
    }

    m_warnings.append(QCoreApplication::translate("YouTube", "YouTube: could not open the audio stream"));
    return {};
}

void YouTubeDecoder::start()
{
    if(m_inner.decoder) {
        m_inner.decoder->start();
    }
}

void YouTubeDecoder::stop()
{
    if(m_inner.decoder) {
        m_inner.decoder->stop();
    }
    m_inner        = {};
    m_trackChanged = false;
}

void YouTubeDecoder::seek(uint64_t pos)
{
    if(m_inner.decoder) {
        m_inner.decoder->seek(pos);
    }
}

AudioDecoder::ReadResult YouTubeDecoder::readAudio(size_t bytes)
{
    if(!m_inner.decoder) {
        return ReadResult::errorResult(u"YouTube stream is not open"_s);
    }
    return m_inner.decoder->readAudio(bytes);
}

AudioBuffer YouTubeDecoder::readBuffer(size_t bytes)
{
    if(!m_inner.decoder) {
        return {};
    }
    return m_inner.decoder->readBuffer(bytes);
}

void YouTubeDecoder::interruptRead()
{
    if(m_inner.decoder) {
        m_inner.decoder->requestAbort();
    }
}

QStringList YouTubeReader::extensions() const
{
    return {};
}

QStringList YouTubeReader::supportedSchemes() const
{
    return youtubeSchemes();
}

bool YouTubeReader::supportsRemoteSources() const
{
    return true;
}

bool YouTubeReader::canReadCover() const
{
    return false;
}

bool YouTubeReader::canWriteMetaData() const
{
    return false;
}

bool YouTubeReader::init(const AudioSource& source)
{
    return parseLink(source.filepath).isValid();
}

bool YouTubeReader::readTrack(const AudioSource& source, Track& track)
{
    const Link link = parseLink(source.filepath.isEmpty() ? track.filepath() : source.filepath);
    if(!link.isValid()) {
        return false;
    }

    if(link.type != LinkType::Video) {
        if(track.title().isEmpty()) {
            track.setTitle(describeLink(link));
        }
        track.setComment(ytdlpTarget(link));
        return true;
    }

    std::optional<VideoInfo> info = cachedVideo(link.id);
    if(!info) {
        QString error;
        info = resolveVideo(link.id, false, {}, &error);
        if(!info) {
            qCWarning(YOUTUBE) << "Could not read" << link.id << error;
            // Keep the item usable; details are filled in when it plays
            if(track.title().isEmpty()) {
                track.setTitle(describeLink(link));
            }
            return true;
        }
    }

    applyToTrack(*info, track, config().splitArtistTitle);
    return true;
}
} // namespace Fooyin::YouTube
