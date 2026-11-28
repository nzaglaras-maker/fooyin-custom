/*
 * Fooyin
 * Copyright © 2023, Luke Taylor <luket@pm.me>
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

#include <core/playlist/playlist.h>
#include <core/track.h>
#include <utils/database/dbmodule.h>

namespace Fooyin {
struct PlaylistInfo
{
    int dbId{-1};
    QString name;
    int index{-1};
    bool isAutoPlaylist{false};
    QString query;
    QString sortQuery;
    bool forceSorted{true};
    QByteArray extraProperties;
};

/** Thread-safe copy of the parts of a playlist that need writing, taken on the main thread. */
struct PlaylistSaveSnapshot
{
    UId id;
    int dbId{-1};
    QString name;
    int index{-1};
    bool isAutoPlaylist{false};
    QString query;
    QString sortQuery;
    bool forceSorted{true};
    QByteArray extraProperties;
    bool modified{false};
    bool tracksModified{false};
    TrackList tracks;

    static PlaylistSaveSnapshot from(const Playlist& playlist);
};
using PlaylistSaveSnapshots = std::vector<PlaylistSaveSnapshot>;

class PlaylistDatabase : public DbModule
{
public:
    std::vector<PlaylistInfo> getAllPlaylists();
    TrackList getPlaylistTracks(const Playlist& playlist, const std::unordered_map<int, Track>& tracks);

    int insertPlaylist(const QString& name, int index, bool isAutoPlaylist, const QString& autoQuery,
                       const QString& autoSortQuery = {}, bool forceSorted = true,
                       const QByteArray& extraProperties = {});

    Track ensureTrack(Track track) const;
    bool savePlaylist(Playlist& playlist);
    bool saveModifiedPlaylists(const PlaylistList& playlists);
    /** Writes snapshots in one transaction; safe to call from any thread with its own connection. */
    bool saveSnapshots(const PlaylistSaveSnapshots& snapshots);
    bool removePlaylist(int id);
    bool renamePlaylist(int id, const QString& name);

private:
    bool writePlaylist(const PlaylistSaveSnapshot& playlist);
    bool insertPlaylistTrack(int playlistId, int trackId, int index);
    bool insertPlaylistTracks(int playlistId, const TrackList& tracks);
    TrackList populatePlaylistTracks(const Playlist& playlist, const std::unordered_map<int, Track>& tracks);
};
} // namespace Fooyin
