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

#include "youtubeplugin.h"

#include "youtubedialog.h"
#include "youtubeinput.h"
#include "youtubepage.h"

#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <core/plugins/coreplugincontext.h>
#include <gui/guiconstants.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/plugins/guiplugincontext.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QMainWindow>
#include <QMenu>
#include <QSet>
#include <QtConcurrentRun>

Q_DECLARE_LOGGING_CATEGORY(YOUTUBE)

using namespace Qt::StringLiterals;

namespace {
bool isExpandable(const Fooyin::Track& track)
{
    const auto link = Fooyin::YouTube::parseLink(track.filepath());
    return link.isValid() && link.type != Fooyin::YouTube::LinkType::Video;
}
} // namespace

namespace Fooyin::YouTube {
void YouTubePlugin::initialise(const CorePluginContext& context)
{
    m_audioLoader     = context.audioLoader;
    m_playlistHandler = context.playlistHandler;
    m_settings        = context.settingsManager;

    loadConfig(m_settings);
    qCInfo(YOUTUBE) << "Using yt-dlp:" << ytdlpExecutable();
}

void YouTubePlugin::initialise(const GuiPluginContext& context)
{
    m_playlistInteractor = context.playlistInteractor;
    m_trackSelection     = context.trackSelection;

    new YouTubePage(m_settings, this);

    auto* actionManager = context.actionManager;
    auto* fileMenu      = actionManager->actionContainer(Constants::Menus::File);

    auto* showDialog = new QAction(tr("&YouTube…"), this);
    showDialog->setStatusTip(tr("Search YouTube, or open a YouTube video, playlist or channel link"));
    auto* showDialogCmd = actionManager->registerAction(showDialog, "YouTube.ShowDialog");
    showDialogCmd->setCategories({tr("File")});
    fileMenu->addAction(showDialogCmd, Actions::Groups::One);
    QObject::connect(showDialog, &QAction::triggered, this, [this]() { this->showDialog(); });

    auto* expandAction = new QAction(tr("Expand YouTube links"), this);
    expandAction->setStatusTip(
        tr("Replace YouTube playlist, channel and search items (e.g. from foobar2000) with their videos"));
    m_trackSelection->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Utilities, "YouTube.Expand", expandAction->text(),
        [this, expandAction](QMenu* menu, const TrackSelection& selection) {
            if(!std::ranges::any_of(selection.tracks, isExpandable)) {
                return;
            }
            auto* action = new QAction(expandAction->text(), menu);
            action->setStatusTip(expandAction->statusTip());
            QObject::connect(action, &QAction::triggered, this, [this, selection]() { expandLinks(selection); });
            menu->addAction(action);
        });
}

void YouTubePlugin::shutdown()
{
    m_stop.request_stop();
    if(m_dialog) {
        m_dialog->close();
    }
}

QString YouTubePlugin::inputName() const
{
    return u"YouTube"_s;
}

InputCreator YouTubePlugin::inputCreator() const
{
    InputCreator creator;
    creator.priority = 50;
    creator.decoder  = [loader = std::weak_ptr<AudioLoader>{m_audioLoader}]() {
        return std::make_unique<YouTubeDecoder>(loader);
    };
    creator.reader = []() {
        return std::make_unique<YouTubeReader>();
    };
    return creator;
}

void YouTubePlugin::showDialog(const QString& input)
{
    if(!m_dialog) {
        m_dialog = new YouTubeDialog(m_playlistInteractor, m_trackSelection, Utils::getMainWindow());
        m_dialog->setAttribute(Qt::WA_DeleteOnClose);
    }
    if(!input.isEmpty()) {
        m_dialog->setInput(input);
        m_dialog->runInput();
    }
    m_dialog->show();
    m_dialog->raise();
    m_dialog->activateWindow();
}

void YouTubePlugin::expandLinks(const TrackSelection& selection)
{
    QStringList paths;
    for(const Track& track : selection.tracks) {
        if(isExpandable(track) && !paths.contains(track.filepath())) {
            paths.push_back(track.filepath());
        }
    }
    if(paths.isEmpty()) {
        return;
    }

    const std::optional<UId> playlistId = selection.playlistId;
    using Expanded                      = std::map<QString, TrackList>;

    auto* watcher = new QFutureWatcher<Expanded>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, playlistId, paths]() {
        watcher->deleteLater();
        const Expanded expanded = watcher->result();
        if(expanded.empty()) {
            return;
        }

        Playlist* playlist = playlistId ? m_playlistHandler->playlistById(*playlistId) : nullptr;
        if(!playlist || playlist->isLocked() || playlist->isAutoPlaylist()) {
            TrackList all;
            for(const auto& tracks : expanded | std::views::values) {
                all.insert(all.end(), tracks.cbegin(), tracks.cend());
            }
            m_playlistInteractor->tracksToCurrentPlaylist(all);
            return;
        }

        TrackList tracks;
        for(const Track& track : playlist->tracks()) {
            if(const auto it = expanded.find(track.filepath()); it != expanded.end()) {
                tracks.insert(tracks.end(), it->second.cbegin(), it->second.cend());
            }
            else {
                tracks.push_back(track);
            }
        }
        m_playlistHandler->replacePlaylistTracks(playlist->id(), tracks);
    });

    watcher->setFuture(QtConcurrent::run([paths, token = m_stop.get_token()]() {
        Expanded expanded;
        for(const QString& path : paths) {
            if(token.stop_requested()) {
                break;
            }
            const ListResult result = listVideos(parseLink(path), token);
            if(!result.error.isEmpty()) {
                qCWarning(YOUTUBE) << "Could not expand" << path << result.error;
            }
            if(result.videos.empty()) {
                continue;
            }
            TrackList tracks;
            for(const VideoInfo& video : result.videos) {
                tracks.push_back(trackForVideo(video));
            }
            expanded.emplace(path, std::move(tracks));
        }
        return expanded;
    }));
}
} // namespace Fooyin::YouTube

#include "moc_youtubeplugin.cpp"
