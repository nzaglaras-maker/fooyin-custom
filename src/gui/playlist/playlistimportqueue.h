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

#include <core/library/musiclibrary.h>
#include <core/track.h>
#include <utils/id.h>

#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>

namespace Fooyin {
class Playlist;
class PlaylistHandler;
class PlaylistImportDialog;

/*!
 * Imports local M3U/M3U8 playlists in small chunks so the import can be paused,
 * stopped, or interrupted (closing fooyin, a crash) and later resumed from the
 * last saved chunk. Progress is kept in playlistimport.json in the config folder.
 */
class PlaylistImportQueue : public QObject
{
    Q_OBJECT

public:
    using AppendFunc = std::function<Playlist*(const QString& name, const TrackList& tracks)>;

    enum class State : uint8_t
    {
        Idle,
        Running,
        Paused,
    };

    struct Entry
    {
        QString name;
        QString path;
        qint64 total{0};
        qint64 next{0};      //!< Next entry to read (in memory)
        qint64 committed{0}; //!< Entries saved to the database (persisted)
    };

    PlaylistImportQueue(PlaylistHandler* handler, MusicLibrary* library, AppendFunc appendFunc,
                        QObject* parent = nullptr);
    ~PlaylistImportQueue() override;

    [[nodiscard]] static bool canImport(const QUrl& url);

    void enqueue(const QList<QPair<QString, QUrl>>& playlists);
    void pause();
    void resume();
    void stop();
    void showDialog();

    [[nodiscard]] State state() const;
    [[nodiscard]] const QList<Entry>& entries() const;
    [[nodiscard]] int completedPlaylists() const;
    [[nodiscard]] qint64 totalEntries() const;
    [[nodiscard]] qint64 importedEntries() const;
    [[nodiscard]] QString currentFile() const;

Q_SIGNALS:
    void changed();

private:
    void load();
    void save() const;
    void commit();
    void startNextChunk();
    void finishChunk(bool cancelled);
    void setState(State state);
    void handleQuit();

    static qint64 countEntries(const QString& path);

    PlaylistHandler* m_handler;
    MusicLibrary* m_library;
    AppendFunc m_appendFunc;

    QList<Entry> m_entries;
    State m_state{State::Idle};
    int m_completed{0};

    ScanRequest m_request;
    bool m_requestActive{false};
    qint64 m_chunkFirst{0};
    TrackList m_chunkTracks;
    QString m_currentFile;

    UId m_currentPlaylistId;
    int m_chunksSinceSave{0};

    QPointer<PlaylistImportDialog> m_dialog;
};
} // namespace Fooyin
