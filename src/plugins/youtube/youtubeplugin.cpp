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

#include "youtubedownloader.h"
#include "youtubedownloadswidget.h"
#include "youtubeinput.h"
#include "youtubepage.h"
#include "youtubewidget.h"

#ifdef FOOYIN_YOUTUBE_VIDEO
#include "youtubevideo.h"
#endif

#include <core/player/playercontroller.h>
#include <core/playlist/playlist.h>
#include <core/playlist/playlisthandler.h>
#include <core/plugins/coreplugincontext.h>
#include <gui/guiconstants.h>
#include <gui/layout/editablelayout.h>
#include <gui/widgetprovider.h>
#include <gui/playlist/playlistinteractor.h>
#include <gui/plugins/guiplugincontext.h>
#include <gui/trackselectioncontroller.h>
#include <utils/actions/actioncontainer.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/settings/settingsmanager.h>
#include <utils/utils.h>

#include <QAction>
#include <QDateTime>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QMainWindow>
#include <QMenu>
#include <QSet>
#include <QTabWidget>
#include <QTimer>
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
    m_playerController = context.playerController;
    m_dspChainStore    = context.dspChainStore;

    loadConfig(m_settings);

    // Look up the next YouTube track's stream while the current track plays, so it starts without a wait
    if(m_playerController) {
        QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                         [this]() { QTimer::singleShot(1500, this, &YouTubePlugin::prefetchUpcoming); });
        QObject::connect(m_playerController, &PlayerController::upcomingTrackChanged, this,
                         [this]() { QTimer::singleShot(0, this, &YouTubePlugin::prefetchUpcoming); });
    }
    qCInfo(YOUTUBE) << "Using yt-dlp:" << ytdlpExecutable();
}

void YouTubePlugin::initialise(const GuiPluginContext& context)
{
    m_playlistInteractor = context.playlistInteractor;
    m_trackSelection     = context.trackSelection;
    m_editableLayout     = context.editableLayout;
    m_downloader         = new YouTubeDownloader(this);

    new YouTubePage(m_settings, this);

    // Add it to the layout (e.g. as a tab) in layout editing mode: Internet → YouTube
    context.widgetProvider->registerWidget(u"YouTube"_s, [this]() { return createWidget(); }, tr("YouTube"));
    context.widgetProvider->setSubMenus(u"YouTube"_s, {tr("Internet")});

    // All YouTube downloads in their own panel, with progress bars and pause/resume/cancel
    context.widgetProvider->registerWidget(
        u"YouTubeDownloads"_s, [this]() { return new YouTubeDownloadsWidget(m_downloader); }, tr("YouTube Downloads"));
    context.widgetProvider->setSubMenus(u"YouTubeDownloads"_s, {tr("Internet")});

#ifdef FOOYIN_YOUTUBE_VIDEO
    // Video of the playing YouTube track: a panel (e.g. in place of the artwork) and a pop-up player
    m_video = new YouTubeVideoController(m_playerController, m_dspChainStore, this);
    auto* widgetProvider = context.widgetProvider;
    widgetProvider->registerWidget(
        u"YouTubeVideo"_s, [this, widgetProvider]() { return new YouTubeVideoWidget(m_video, widgetProvider); },
        tr("YouTube Video"));
    widgetProvider->setSubMenus(u"YouTubeVideo"_s, {tr("Internet")});
#endif

    auto* actionManager = context.actionManager;
    auto* fileMenu      = actionManager->actionContainer(Constants::Menus::File);

    auto* showYouTube = new QAction(tr("&YouTube…"), this);
    showYouTube->setStatusTip(tr("Search YouTube, or open a YouTube video, playlist or channel link"));
    auto* showYouTubeCmd = actionManager->registerAction(showYouTube, "YouTube.ShowDialog");
    showYouTubeCmd->setCategories({tr("File")});
    fileMenu->addAction(showYouTubeCmd, Actions::Groups::One);
    QObject::connect(showYouTube, &QAction::triggered, this, [this]() { this->showYouTube(); });

#ifdef FOOYIN_YOUTUBE_VIDEO
    auto* showVideo = new QAction(tr("YouTube &Video Player…"), this);
    showVideo->setStatusTip(tr("Show the video of the playing YouTube track in a pop-up player"));
    auto* showVideoCmd = actionManager->registerAction(showVideo, "YouTube.ShowVideo");
    showVideoCmd->setCategories({tr("File")});
    fileMenu->addAction(showVideoCmd, Actions::Groups::One);
    QObject::connect(showVideo, &QAction::triggered, this, [this]() {
        if(m_video) {
            m_video->showWindow();
        }
    });
#endif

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

void YouTubePlugin::prefetchUpcoming()
{
    if(!m_playerController || m_stop.stop_requested()) {
        return;
    }

    const Track upcoming = m_playerController->upcomingTrack();
    if(!upcoming.isValid()) {
        return;
    }

    const Link link = parseLink(upcoming.filepath());
    if(link.type != LinkType::Video || link.id.isEmpty() || m_prefetching.contains(link.id)) {
        return;
    }

    // Already resolved recently (resolveVideo reuses a cached stream that is still fresh)
    if(const auto cached = cachedVideo(link.id); cached && !cached->streamUrl.isEmpty()
       && (cached->isLive || cached->expiresAtMs - QDateTime::currentMSecsSinceEpoch() > 30LL * 60 * 1000)) {
        return;
    }

    m_prefetching.insert(link.id);
    qCDebug(YOUTUBE) << "Prefetching upcoming track" << link.id;

    auto* watcher = new QFutureWatcher<void>(this);
    QObject::connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher, id = link.id]() {
        m_prefetching.remove(id);
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([id = link.id, token = m_stop.get_token()]() {
        QString error;
        (void)resolveVideo(id, false, token, &error);
    }));
}

void YouTubePlugin::shutdown()
{
    m_stop.request_stop();
    if(m_downloader) {
        m_downloader->cancelAll();
    }
    if(m_window) {
        m_window->close();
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

YouTubeWidget* YouTubePlugin::createWidget()
{
    return new YouTubeWidget(m_playlistInteractor, m_trackSelection, m_downloader);
}

void YouTubePlugin::showYouTube(const QString& input)
{
    YouTubeWidget* widget{nullptr};

    // Prefer the one in the layout: bring its tab to the front
    if(m_editableLayout) {
        const auto widgets = m_editableLayout->findWidgetsByType<YouTubeWidget>();
        if(!widgets.empty()) {
            widget = widgets.front();
            for(QWidget* page = widget; page && page->parentWidget(); page = page->parentWidget()) {
                if(auto* tabs = qobject_cast<QTabWidget*>(page->parentWidget()->parentWidget())) {
                    if(const int index = tabs->indexOf(page); index >= 0) {
                        tabs->setCurrentIndex(index);
                    }
                }
            }
        }
    }

    // Otherwise use a separate window
    if(!widget) {
        if(!m_window) {
            m_window = createWidget();
        }
        widget = m_window;
        widget->showStandaloneWindow(tr("YouTube"), u"YouTube/Window"_s, QSize{860, 560});
    }

    if(!input.isEmpty()) {
        widget->setInput(input);
        widget->runInput();
    }
    widget->window()->raise();
    widget->window()->activateWindow();
    widget->focusSearch();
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
