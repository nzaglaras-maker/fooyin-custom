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

#include <utils/settings/settingspage.h>

namespace Fooyin {
class SettingsManager;

namespace YouTube {
//! Reads the stored settings into the shared config used by the decoder/reader
void loadConfig(SettingsManager* settings);

class YouTubePage : public SettingsPage
{
    Q_OBJECT

public:
    explicit YouTubePage(SettingsManager* settings, QObject* parent = nullptr);
};
} // namespace YouTube
} // namespace Fooyin
