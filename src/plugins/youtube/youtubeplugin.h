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

#include <core/engine/inputplugin.h>
#include <core/plugins/coreplugin.h>
#include <core/plugins/plugin.h>
#include <gui/plugins/guiplugin.h>
#include <utils/id.h>

#include <QPointer>
#include <QSet>

#include <map>
#include <stop_token>

namespace Fooyin {
class AudioLoader;
class DspChainStore;
class EditableLayout;
class PlayerController;
class PlaylistHandler;
class PlaylistInteractor;
class SettingsManager;
class TrackSelectionController;
struct TrackSelection;

namespace YouTube {
class YouTubeDownloader;
class YouTubeVideoController;
class YouTubeWidget;

class YouTubePlugin : public QObject,
                      public Plugin,
                      public CorePlugin,
                      public InputPlugin,
                      public GuiPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID FOOYIN_PLUGIN_IID FILE "youtube.json")
    Q_INTERFACES(Fooyin::Plugin Fooyin::CorePlugin Fooyin::InputPlugin Fooyin::GuiPlugin)

public:
    void initialise(const CorePluginContext& context) override;
    void initialise(const GuiPluginContext& context) override;
    void shutdown() override;

    [[nodiscard]] QString inputName() const override;
    [[nodiscard]] InputCreator inputCreator() const override;

private:
    void showYouTube(const QString& input = {});
    YouTubeWidget* createWidget();
    void expandLinks(const TrackSelection& selection);
    void prefetchUpcoming();

    std::shared_ptr<AudioLoader> m_audioLoader;
    PlaylistHandler* m_playlistHandler{nullptr};
    PlayerController* m_playerController{nullptr};
    DspChainStore* m_dspChainStore{nullptr};
    QSet<QString> m_prefetching;
    SettingsManager* m_settings{nullptr};
    PlaylistInteractor* m_playlistInteractor{nullptr};
    TrackSelectionController* m_trackSelection{nullptr};
    EditableLayout* m_editableLayout{nullptr};
    YouTubeDownloader* m_downloader{nullptr};
    YouTubeVideoController* m_video{nullptr};
    QPointer<YouTubeWidget> m_window;
    std::stop_source m_stop;
};
} // namespace YouTube
} // namespace Fooyin
