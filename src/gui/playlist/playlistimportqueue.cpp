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

#include "playlistimportqueue.h"

#include "playlistimportdialog.h"

#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <core/playlist/playlistparser.h>
#include <gui/guiutils.h>
#include <utils/fypaths.h>
#include <utils/utils.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QMainWindow>
#include <QSaveFile>
#include <QTimer>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(PL_IMPORT, "fy.playlistimport")

using namespace Qt::StringLiterals;

namespace {
//! Entries read per scan request; pausing loses at most one chunk of work.
constexpr qint64 ChunkSize = 500;
//! Large playlists are written to the database every few chunks rather than every chunk.
constexpr int ChunksPerSave = 10;

QString queueFilePath()
{
    // configPath(name) creates a *directory* called name, so append the file name ourselves
    return Fooyin::Utils::configPath() + u"/playlistimport.json"_s;
}
} // namespace

namespace Fooyin {
PlaylistImportQueue::PlaylistImportQueue(PlaylistHandler* handler, MusicLibrary* library, AppendFunc appendFunc,
                                         QObject* parent)
    : QObject{parent}
    , m_handler{handler}
    , m_library{library}
    , m_appendFunc{std::move(appendFunc)}
{
    QObject::connect(m_library, &MusicLibrary::tracksScanned, this, [this](int id, const TrackList& tracks) {
        if(m_requestActive && id == m_request.id) {
            m_chunkTracks.insert(m_chunkTracks.end(), tracks.cbegin(), tracks.cend());
        }
    });
    QObject::connect(m_library, &MusicLibrary::scanFinished, this,
                     [this](int id, ScanRequest::Type /*type*/, bool cancelled) {
                         if(m_requestActive && id == m_request.id) {
                             finishChunk(cancelled);
                         }
                     });
    QObject::connect(m_library, &MusicLibrary::scanProgress, this, [this](const ScanProgress& progress) {
        if(m_requestActive && progress.id == m_request.id && !progress.file.isEmpty()) {
            m_currentFile = progress.file;
            Q_EMIT changed();
        }
    });
    QObject::connect(qApp, &QCoreApplication::aboutToQuit, this, &PlaylistImportQueue::handleQuit);

    load();

    if(!m_entries.empty()) {
        // An import was interrupted last time: offer to resume once the window is up
        m_state = State::Paused;
        QTimer::singleShot(1500, this, &PlaylistImportQueue::showDialog);
    }
}

PlaylistImportQueue::~PlaylistImportQueue() = default;

bool PlaylistImportQueue::canImport(const QUrl& url)
{
    if(!url.isLocalFile()) {
        return false;
    }
    const QString suffix = QFileInfo{url.toLocalFile()}.suffix().toLower();
    return suffix == "m3u"_L1 || suffix == "m3u8"_L1;
}

void PlaylistImportQueue::enqueue(const QList<QPair<QString, QUrl>>& playlists)
{
    for(const auto& [name, url] : playlists) {
        const QString path = url.toLocalFile();
        m_entries.push_back({.name = name, .path = path, .total = countEntries(path), .next = 0, .committed = 0});
    }
    save();

    showDialog();
    if(m_state != State::Paused) {
        resume();
    }
    else {
        Q_EMIT changed();
    }
}

void PlaylistImportQueue::pause()
{
    if(m_state != State::Running) {
        return;
    }

    setState(State::Paused);
    if(m_requestActive && m_request.cancel) {
        // finishChunk() will discard the partial chunk
        m_request.cancel();
    }
    commit();
}

void PlaylistImportQueue::resume()
{
    if(m_entries.empty()) {
        setState(State::Idle);
        return;
    }

    setState(State::Running);
    if(!m_requestActive) {
        startNextChunk();
    }
}

void PlaylistImportQueue::stop()
{
    const bool wasActive = m_requestActive;
    setState(State::Idle);
    if(wasActive && m_request.cancel) {
        m_request.cancel();
    }
    commit();

    m_entries.clear();
    m_completed = 0;
    m_currentPlaylistId = {};
    QFile::remove(queueFilePath());
    Q_EMIT changed();
}

void PlaylistImportQueue::showDialog()
{
    if(!m_dialog) {
        m_dialog = new PlaylistImportDialog(this, Utils::getMainWindow());
    }
    m_dialog->show();
    m_dialog->raise();
    m_dialog->activateWindow();
}

PlaylistImportQueue::State PlaylistImportQueue::state() const
{
    return m_state;
}

const QList<PlaylistImportQueue::Entry>& PlaylistImportQueue::entries() const
{
    return m_entries;
}

int PlaylistImportQueue::completedPlaylists() const
{
    return m_completed;
}

qint64 PlaylistImportQueue::totalEntries() const
{
    qint64 total{0};
    for(const auto& entry : m_entries) {
        total += entry.total;
    }
    return total;
}

qint64 PlaylistImportQueue::importedEntries() const
{
    qint64 imported{0};
    for(const auto& entry : m_entries) {
        imported += std::min(entry.next, entry.total);
    }
    return imported;
}

QString PlaylistImportQueue::currentFile() const
{
    return m_currentFile;
}

void PlaylistImportQueue::load()
{
    QFile file{queueFilePath()};
    if(!file.open(QIODevice::ReadOnly)) {
        return;
    }

    const QJsonArray array = QJsonDocument::fromJson(file.readAll()).object().value("playlists"_L1).toArray();
    for(const auto& value : array) {
        const QJsonObject obj = value.toObject();
        Entry entry{.name      = obj.value("name"_L1).toString(),
                    .path      = obj.value("path"_L1).toString(),
                    .total     = obj.value("total"_L1).toInteger(),
                    .next      = obj.value("next"_L1).toInteger(),
                    .committed = obj.value("next"_L1).toInteger()};
        if(!entry.name.isEmpty() && QFile::exists(entry.path)) {
            m_entries.push_back(entry);
        }
    }
}

void PlaylistImportQueue::save() const
{
    if(m_entries.empty()) {
        QFile::remove(queueFilePath());
        return;
    }

    QJsonArray array;
    for(const auto& entry : m_entries) {
        array.append(QJsonObject{{u"name"_s, entry.name},
                                 {u"path"_s, entry.path},
                                 {u"total"_s, entry.total},
                                 {u"next"_s, entry.committed}});
    }

    QSaveFile file{queueFilePath()};
    if(file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument{QJsonObject{{u"playlists"_s, array}}}.toJson());
        file.commit();
    }
}

void PlaylistImportQueue::commit()
{
    // Write the playlist first, then record how far it got, so progress never runs ahead of saved tracks
    if(m_currentPlaylistId.isValid()) {
        m_handler->savePlaylist(m_currentPlaylistId);
    }
    if(!m_entries.empty()) {
        m_entries.front().committed = m_entries.front().next;
    }
    m_chunksSinceSave = 0;
    save();
}

void PlaylistImportQueue::startNextChunk()
{
    if(m_state != State::Running || m_requestActive) {
        return;
    }

    if(m_entries.empty()) {
        setState(State::Idle);
        return;
    }

    const Entry& entry = m_entries.front();
    m_chunkFirst       = entry.next;
    m_chunkTracks.clear();

    const QUrl url
        = PlaylistParser::withEntryWindow(QUrl::fromLocalFile(entry.path), static_cast<size_t>(m_chunkFirst),
                                          static_cast<size_t>(ChunkSize));
    m_requestActive = true;
    m_request       = m_library->loadPlaylist({url});
    Q_EMIT changed();
}

void PlaylistImportQueue::finishChunk(bool cancelled)
{
    m_requestActive = false;
    TrackList tracks{std::move(m_chunkTracks)};
    m_chunkTracks.clear();

    if(m_entries.empty()) {
        return;
    }

    Entry& entry = m_entries.front();

    if(cancelled) {
        // Partial chunk is discarded; it will be read again on resume
        entry.next = m_chunkFirst;
        if(m_state == State::Running) {
            setState(State::Paused);
        }
        Q_EMIT changed();
        return;
    }

    if(!tracks.empty()) {
        if(Playlist* playlist = m_appendFunc(entry.name, tracks)) {
            m_currentPlaylistId = playlist->id();
        }
    }

    entry.next = m_chunkFirst + ChunkSize;

    // Past the counted end and the window came back empty: this playlist is done
    const bool finished = entry.next > entry.total && tracks.empty();
    if(finished) {
        entry.next = entry.total;
        commit();
        qCInfo(PL_IMPORT) << "Imported playlist" << entry.name;
        m_entries.pop_front();
        ++m_completed;
        m_currentPlaylistId = {};
        save();
    }
    else if(++m_chunksSinceSave >= ChunksPerSave) {
        commit();
    }

    Q_EMIT changed();

    if(m_entries.empty()) {
        setState(State::Idle);
        return;
    }

    if(m_state == State::Running) {
        QTimer::singleShot(0, this, &PlaylistImportQueue::startNextChunk);
    }
}

void PlaylistImportQueue::setState(State state)
{
    if(std::exchange(m_state, state) != state) {
        Q_EMIT changed();
    }
}

void PlaylistImportQueue::handleQuit()
{
    // Keep the queue on disk so the import can resume next time
    // (next still points at the start of any chunk in flight, so that chunk is read again)
    if(m_requestActive && m_request.cancel) {
        m_request.cancel();
    }
    if(!m_entries.empty()) {
        commit();
    }
}

qint64 PlaylistImportQueue::countEntries(const QString& path)
{
    // Same counting rule as M3uParser::countEntries(): non-empty lines that are not comments
    QFile file{path};
    if(!file.open(QIODevice::ReadOnly)) {
        return 0;
    }

    qint64 entries{0};
    while(!file.atEnd()) {
        QByteArray line = file.readLine().trimmed();
        if(line.startsWith("\xEF\xBB\xBF")) {
            line.remove(0, 3);
        }
        if(!line.isEmpty() && !line.startsWith('#')) {
            ++entries;
        }
    }
    return entries;
}
} // namespace Fooyin
