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

#include "keybpmanalyser.h"

#include <core/plugins/coreplugin.h>
#include <core/plugins/plugin.h>
#include <core/track.h>
#include <gui/plugins/guiplugin.h>

#include <QFutureWatcher>

#include <atomic>
#include <deque>
#include <memory>
#include <optional>
#include <set>

namespace Fooyin {
class MusicLibrary;
class PlayerController;
class SettingsManager;
class TrackSelectionController;

namespace KeyBpm {
/*!
 * Detects the tempo (aubio) and musical key (libkeyfinder) of tracks and shows them like Mixed In Key:
 * %bpm%, %initialkey% (e.g. Am), %camelot% (e.g. 8A) and %keyname% (e.g. A minor).
 * Results are stored in fooyin's database only; music files are never modified.
 */
class KeyBpmPlugin : public QObject,
                     public Plugin,
                     public CorePlugin,
                     public GuiPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FOOYIN_PLUGIN_IID FILE "keybpm.json")
    Q_INTERFACES(Fooyin::Plugin Fooyin::CorePlugin Fooyin::GuiPlugin)

public:
    KeyBpmPlugin();
    ~KeyBpmPlugin() override;

    void initialise(const CorePluginContext& context) override;
    void initialise(const GuiPluginContext& context) override;
    void shutdown() override;

private:
    struct Job
    {
        int trackId{-1};
        bool force{false};
    };

    void playingTrackChanged(const Track& track);
    void analyseSelection();
    void requestTrack(const Track& track, bool force, bool urgent);
    //! Fills %camelot% / %keyname% from key and BPM tags the file already has. Returns true if nothing is left to do.
    bool completeFromExistingTags(Track& track) const;
    void startNext();
    void finishJob(const Job& job, const std::optional<AnalysisResult>& result);

    std::shared_ptr<AudioLoader> m_audioLoader;
    MusicLibrary* m_library{nullptr};
    PlayerController* m_playerController{nullptr};
    SettingsManager* m_settings{nullptr};
    TrackSelectionController* m_selectionController{nullptr};

    std::deque<Job> m_queue;
    std::set<int> m_queuedIds;
    std::optional<Job> m_current;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    QFutureWatcher<std::optional<AnalysisResult>>* m_watcher{nullptr};
};
} // namespace KeyBpm
} // namespace Fooyin
