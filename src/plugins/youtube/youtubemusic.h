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

#include <stop_token>

namespace Fooyin::YouTube {
/*!
 * Searches YouTube Music for songs, albums, artists or playlists (the type is link.searchType).
 * Songs come with their artist, album and length. Pass link.continuation for the next page.
 * Runs synchronously: call it from a worker thread.
 */
[[nodiscard]] ListResult musicSearch(const Link& link, const std::stop_token& token = {});

/*!
 * A YouTube Music artist page: the artist's top songs, a row for all of their songs,
 * then their albums and singles. Runs synchronously: call it from a worker thread.
 */
[[nodiscard]] ListResult musicArtist(const QString& channelId, const std::stop_token& token = {});
} // namespace Fooyin::YouTube
