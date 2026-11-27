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

#include <core/engine/audioinput.h>
#include <core/engine/audioloader.h>

#include <memory>

namespace Fooyin::YouTube {
//! URI schemes used by foo_youtube links
[[nodiscard]] QStringList youtubeSchemes();

/*!
 * Plays YouTube videos: resolves the audio stream with yt-dlp when playback starts
 * (stream URLs expire) and decodes it with fooyin's own remote-stream/FFmpeg path.
 */
class YouTubeDecoder : public AudioDecoder
{
public:
    explicit YouTubeDecoder(std::weak_ptr<AudioLoader> audioLoader);
    ~YouTubeDecoder() override;

    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] QStringList supportedSchemes() const override;
    [[nodiscard]] bool supportsRemoteSources() const override;
    [[nodiscard]] bool needsMoreInput() const override;
    [[nodiscard]] bool isSeekable() const override;
    [[nodiscard]] int playbackPrebufferMs() const override;
    [[nodiscard]] QStringList takeWarnings() override;
    [[nodiscard]] bool trackHasChanged() const override;
    [[nodiscard]] Track changedTrack() const override;
    [[nodiscard]] int bitrate() const override;

    std::optional<AudioFormat> init(const AudioSource& source, const Track& track, DecoderOptions options) override;
    void start() override;
    void stop() override;
    void seek(uint64_t pos) override;
    ReadResult readAudio(size_t bytes) override;
    AudioBuffer readBuffer(size_t bytes) override;

protected:
    void interruptRead() override;

private:
    std::weak_ptr<AudioLoader> m_audioLoader;
    LoadedDecoder m_inner;
    Track m_track;
    QStringList m_warnings;
    bool m_trackChanged{false};
};

//! Reads YouTube video metadata (title, channel, duration...) with yt-dlp
class YouTubeReader : public AudioReader
{
public:
    [[nodiscard]] QStringList extensions() const override;
    [[nodiscard]] QStringList supportedSchemes() const override;
    [[nodiscard]] bool supportsRemoteSources() const override;
    [[nodiscard]] bool canReadCover() const override;
    [[nodiscard]] bool canWriteMetaData() const override;

    bool init(const AudioSource& source) override;
    [[nodiscard]] bool readTrack(const AudioSource& source, Track& track) override;
};
} // namespace Fooyin::YouTube
