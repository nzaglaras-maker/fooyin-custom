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

#include "youtubedownloader.h"

#include <QDir>
#include <QLoggingCategory>
#include <QProcess>

Q_DECLARE_LOGGING_CATEGORY(YOUTUBE)

using namespace Qt::StringLiterals;

namespace {
constexpr int MaxConcurrentDownloads = 2;
constexpr qsizetype MaxStderrBytes   = 32 * 1024;

// Markers for the lines we ask yt-dlp to print, so they can be told apart from anything else on stdout
constexpr auto ProgressMarker = "FYPROGRESS ";
constexpr auto FileMarker     = "FYFILE ";
} // namespace

namespace Fooyin::YouTube {
YouTubeDownloader::YouTubeDownloader(QObject* parent)
    : QObject{parent}
{ }

YouTubeDownloader::~YouTubeDownloader()
{
    cancelAll();
}

int YouTubeDownloader::download(const std::vector<VideoInfo>& videos, Kind kind, const QString& audioFormat)
{
    const Config cfg     = config();
    const QString folder = kind == Kind::Audio ? audioDownloadDir(cfg) : videoDownloadDir(cfg);
    const QString format = kind == Kind::Audio ? audioFormat.trimmed().toLower() : QString{};

    int queued{0};
    for(const VideoInfo& video : videos) {
        if(!isValidVideoId(video.id)) {
            continue;
        }
        const bool alreadyQueued = std::ranges::any_of(m_jobs, [&video, kind, &format](const Job& job) {
            return job.videoId == video.id && job.kind == kind && job.audioFormat == format && isActive(job.state);
        });
        if(alreadyQueued) {
            continue;
        }

        Job job;
        job.id      = m_nextId++;
        job.kind    = kind;
        job.audioFormat = format;
        job.videoId = video.id;
        job.title   = video.title.isEmpty() ? video.id : video.title;
        job.folder  = folder;
        m_jobs.push_back(job);
        ++queued;
        Q_EMIT jobAdded(job.id);
    }

    startNext();
    return queued;
}

void YouTubeDownloader::cancel(int id)
{
    Job* job = findJob(id);
    if(!job || !isActive(job->state)) {
        return;
    }

    job->state = State::Cancelled;
    if(const auto it = std::ranges::find(m_running, id, &Running::id); it != m_running.end()) {
        if(it->process) {
            it->process->disconnect(this);
            it->process->kill();
            it->process->waitForFinished(3000);
            it->process->deleteLater();
        }
        m_running.erase(it);
    }
    Q_EMIT jobChanged(id);
    startNext();
}

void YouTubeDownloader::clearFinished()
{
    std::erase_if(m_jobs, [](const Job& job) { return !isActive(job.state); });
    Q_EMIT jobsCleared();
}

void YouTubeDownloader::cancelAll()
{
    for(Job& job : m_jobs) {
        if(isActive(job.state)) {
            job.state = State::Cancelled;
        }
    }
    for(Running& running : m_running) {
        if(running.process) {
            running.process->disconnect(this);
            running.process->kill();
            running.process->waitForFinished(3000);
            delete running.process;
        }
    }
    m_running.clear();
}

const std::vector<YouTubeDownloader::Job>& YouTubeDownloader::jobs() const
{
    return m_jobs;
}

const YouTubeDownloader::Job* YouTubeDownloader::job(int id) const
{
    const auto it = std::ranges::find(m_jobs, id, &Job::id);
    return it != m_jobs.cend() ? &*it : nullptr;
}

QString YouTubeDownloader::stateText(const Job& job)
{
    switch(job.state) {
        case State::Queued:
            return tr("Waiting");
        case State::Running: {
            QString text = tr("%1%").arg(job.percent, 0, 'f', 1);
            if(!job.speed.isEmpty()) {
                text += u"  "_s + job.speed;
            }
            if(!job.eta.isEmpty()) {
                text += u"  "_s + tr("%1 left").arg(job.eta);
            }
            return text;
        }
        case State::Processing:
            return job.kind == Kind::Audio ? tr("Converting…") : tr("Merging…");
        case State::Done:
            return tr("Done");
        case State::Failed:
            return tr("Failed: %1").arg(job.error);
        case State::Cancelled:
            return tr("Cancelled");
    }
    return {};
}

bool YouTubeDownloader::isActive(State state)
{
    return state == State::Queued || state == State::Running || state == State::Processing;
}

YouTubeDownloader::Job* YouTubeDownloader::findJob(int id)
{
    const auto it = std::ranges::find(m_jobs, id, &Job::id);
    return it != m_jobs.end() ? &*it : nullptr;
}

void YouTubeDownloader::startNext()
{
    for(Job& job : m_jobs) {
        if(std::cmp_greater_equal(m_running.size(), MaxConcurrentDownloads)) {
            return;
        }
        if(job.state == State::Queued) {
            startJob(job);
        }
    }
}

QStringList YouTubeDownloader::argsFor(const Job& job) const
{
    const Config cfg = config();

    QStringList args = baseArgs();
    args.removeAll(u"--no-progress"_s);
    args << u"--progress"_s << u"--newline"_s << u"--progress-template"_s
         << u"download:%1%(progress._percent_str)s|%(progress._speed_str)s|%(progress._eta_str)s"_s.arg(
                QLatin1String{ProgressMarker})
         << u"--print"_s << u"after_move:%1%(filepath)s"_s.arg(QLatin1String{FileMarker}) << u"--no-simulate"_s
         << u"--no-playlist"_s << u"--windows-filenames"_s << u"-P"_s << QDir::toNativeSeparators(job.folder)
         << u"-o"_s << u"%(title).150B [%(id)s].%(ext)s"_s;

    if(job.kind == Kind::Audio) {
        args << u"-f"_s << u"bestaudio/best"_s << u"-x"_s;
        const QString format = job.audioFormat.isEmpty() ? cfg.audioFormat.trimmed().toLower() : job.audioFormat;
        if(!format.isEmpty() && format != "best"_L1) {
            args << u"--audio-format"_s << format;
        }
        args << u"--audio-quality"_s << u"0"_s << u"--embed-metadata"_s;
        if(format != "wav"_L1) {
            args << u"--embed-thumbnail"_s;
        }
    }
    else {
        const QString quality = cfg.videoQuality.trimmed().toLower();
        bool isNumber{false};
        const int height = quality.toInt(&isNumber);
        if(isNumber && height > 0) {
            args << u"-f"_s << u"bv*[height<=%1]+ba/b[height<=%1]/bv*+ba/b"_s.arg(height);
        }
        else {
            args << u"-f"_s << u"bv*+ba/b"_s;
        }
        // Highest resolution first; at the same resolution prefer H.264/AAC, which play almost everywhere
        args << u"-S"_s << u"res,fps,vcodec:h264,acodec:aac"_s << u"--merge-output-format"_s << u"mp4"_s
             << u"--embed-metadata"_s << u"--embed-thumbnail"_s << u"--embed-chapters"_s;
    }

    args << u"--"_s << watchUrl(job.videoId);
    return args;
}

void YouTubeDownloader::startJob(Job& job)
{
    if(!QDir{}.mkpath(job.folder)) {
        job.state = State::Failed;
        job.error = tr("Could not create folder %1").arg(QDir::toNativeSeparators(job.folder));
        Q_EMIT jobChanged(job.id);
        return;
    }

    auto* process = new QProcess(this);
    configureProcess(*process);
    process->setWorkingDirectory(job.folder);

    const int id = job.id;
    m_running.push_back({.id = id, .process = process, .stdoutBuffer = {}, .stderrData = {}});

    QObject::connect(process, &QProcess::readyReadStandardOutput, this, [this, id]() { readOutput(id); });
    QObject::connect(process, &QProcess::readyReadStandardError, this, [this, id, process]() {
        const auto it = std::ranges::find(m_running, id, &Running::id);
        if(it == m_running.end()) {
            return;
        }
        it->stderrData += process->readAllStandardError();
        if(it->stderrData.size() > MaxStderrBytes) {
            it->stderrData = it->stderrData.right(MaxStderrBytes);
        }
    });
    QObject::connect(process, &QProcess::finished, this, [this, id](int exitCode, QProcess::ExitStatus status) {
        processFinished(id, exitCode, status == QProcess::CrashExit);
    });
    QObject::connect(process, &QProcess::errorOccurred, this, [this, id, process](QProcess::ProcessError error) {
        if(error == QProcess::FailedToStart) {
            if(Job* failed = findJob(id)) {
                failed->state = State::Failed;
                failed->error = tr("Could not run yt-dlp: %1").arg(process->errorString());
                Q_EMIT jobChanged(id);
            }
            std::erase_if(m_running, [id](const Running& running) { return running.id == id; });
            process->deleteLater();
            startNext();
        }
    });

    job.state   = State::Running;
    job.percent = 0.0;
    Q_EMIT jobChanged(id);

    const QStringList args = argsFor(job);
    qCInfo(YOUTUBE) << "Downloading" << job.videoId << "to" << job.folder;
    process->start(ytdlpExecutable(), args, QIODevice::ReadOnly);
}

void YouTubeDownloader::readOutput(int id)
{
    const auto it = std::ranges::find(m_running, id, &Running::id);
    Job* job      = findJob(id);
    if(it == m_running.end() || !it->process || !job) {
        return;
    }

    it->stdoutBuffer += it->process->readAllStandardOutput();

    bool changed{false};
    qsizetype newline{-1};
    while((newline = it->stdoutBuffer.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(it->stdoutBuffer.left(newline)).trimmed();
        it->stdoutBuffer.remove(0, newline + 1);

        if(line.startsWith(QLatin1String{ProgressMarker})) {
            const QStringList parts = line.mid(qsizetype(qstrlen(ProgressMarker))).split(u'|');
            QString percentText     = parts.value(0).trimmed();
            percentText.remove(u'%');
            bool ok{false};
            const double percent = percentText.toDouble(&ok);
            if(ok) {
                job->percent = percent;
                job->speed   = parts.value(1).trimmed();
                job->eta     = parts.value(2).trimmed();
                if(job->speed.contains("Unknown"_L1, Qt::CaseInsensitive) || job->speed == "N/A"_L1) {
                    job->speed.clear();
                }
                if(job->eta.contains("Unknown"_L1, Qt::CaseInsensitive) || job->eta == "N/A"_L1) {
                    job->eta.clear();
                }
                // Each part (video, then audio) goes to 100%; after that yt-dlp converts or merges
                job->state = percent >= 100.0 ? State::Processing : State::Running;
                changed    = true;
            }
        }
        else if(line.startsWith(QLatin1String{FileMarker})) {
            job->filePath = QDir::fromNativeSeparators(line.mid(qsizetype(qstrlen(FileMarker))).trimmed());
            changed       = true;
        }
    }

    if(changed) {
        Q_EMIT jobChanged(id);
    }
}

void YouTubeDownloader::processFinished(int id, int exitCode, bool crashed)
{
    readOutput(id);

    const auto it = std::ranges::find(m_running, id, &Running::id);
    QByteArray stderrData;
    if(it != m_running.end()) {
        stderrData = it->stderrData;
        if(it->process) {
            stderrData += it->process->readAllStandardError();
            it->process->deleteLater();
        }
        m_running.erase(it);
    }

    if(Job* job = findJob(id); job && isActive(job->state)) {
        if(!crashed && exitCode == 0) {
            job->state   = State::Done;
            job->percent = 100.0;
            job->speed.clear();
            job->eta.clear();
            qCInfo(YOUTUBE) << "Downloaded" << job->videoId << "to" << job->filePath;
        }
        else {
            job->state = State::Failed;
            job->error = errorFromOutput(stderrData);
            if(job->error.isEmpty()) {
                job->error = crashed ? tr("yt-dlp crashed") : tr("yt-dlp exited with code %1").arg(exitCode);
            }
            qCWarning(YOUTUBE) << "Download failed" << job->videoId << job->error;
        }
        Q_EMIT jobChanged(id);
        if(job->state == State::Done) {
            Q_EMIT downloadFinished(id);
        }
    }

    startNext();
}
} // namespace Fooyin::YouTube

#include "moc_youtubedownloader.cpp"
