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

#include "youtubeutils.h"

#include <QObject>
#include <QPointer>

#include <vector>

class QProcess;

namespace Fooyin::YouTube {
//! Downloads videos, or their audio, with yt-dlp in the background (a few at a time)
class YouTubeDownloader : public QObject
{
    Q_OBJECT

public:
    enum class Kind : uint8_t
    {
        Audio,
        Video,
    };

    enum class State : uint8_t
    {
        Queued,
        Running,
        Processing,
        Done,
        Failed,
        Cancelled,
        //! Stopped by the user; resuming continues from the partly downloaded file
        Paused,
    };

    struct Job
    {
        int id{0};
        Kind kind{Kind::Audio};
        //! Audio format for this download (mp3, wav, ...); empty uses the format from the settings
        QString audioFormat;
        State state{State::Queued};
        QString videoId;
        QString title;
        QString folder;
        //! Name the file after the video title only (no "[video id]" suffix)
        bool plainName{false};
        double percent{0.0};
        QString speed;
        QString eta;
        QString filePath;
        QString error;
    };

    explicit YouTubeDownloader(QObject* parent = nullptr);
    ~YouTubeDownloader() override;

    //! Queues downloads of @p videos; returns the number queued (videos already queued/running are skipped).
    //! @p audioFormat (mp3, wav, ...) overrides the audio format from the settings for audio downloads.
    int download(const std::vector<VideoInfo>& videos, Kind kind, const QString& audioFormat = {});
    /*!
     * Queues downloads of @p videos into a subfolder named @p folderName (made safe for file names) of the
     * download folder, with files named after the video titles. Returns the number queued.
     */
    int downloadToFolder(const std::vector<VideoInfo>& videos, Kind kind, const QString& folderName,
                         const QString& audioFormat = {});
    //! The folder downloadToFolder() saves into for @p folderName
    [[nodiscard]] static QString folderFor(Kind kind, const QString& folderName);
    void cancel(int id);
    //! Pauses a waiting or downloading job (yt-dlp keeps the partial file, so resuming continues from there)
    void pause(int id);
    void resume(int id);
    //! Removes finished, failed and cancelled downloads from the list
    void clearFinished();
    void cancelAll();

    [[nodiscard]] const std::vector<Job>& jobs() const;
    [[nodiscard]] const Job* job(int id) const;

    [[nodiscard]] static QString stateText(const Job& job);
    [[nodiscard]] static bool isActive(State state);

Q_SIGNALS:
    void jobAdded(int id);
    void jobChanged(int id);
    void jobsCleared();
    //! Emitted when a download has finished successfully
    void downloadFinished(int id);

private:
    struct Running
    {
        int id;
        QPointer<QProcess> process;
        QByteArray stdoutBuffer;
        QByteArray stderrData;
    };

    int queue(const std::vector<VideoInfo>& videos, Kind kind, const QString& folder, bool plainName,
              const QString& audioFormat);
    Job* findJob(int id);
    void startNext();
    void startJob(Job& job);
    void readOutput(int id);
    void processFinished(int id, int exitCode, bool crashed);
    [[nodiscard]] QStringList argsFor(const Job& job) const;

    std::vector<Job> m_jobs;
    std::vector<Running> m_running;
    int m_nextId{1};
};
} // namespace Fooyin::YouTube
