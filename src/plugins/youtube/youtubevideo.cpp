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

#include "youtubevideo.h"

#include "youtubeutils.h"

#include <core/player/playercontroller.h>
#include <core/track.h>
#include <gui/widgetprovider.h>

#include <QAction>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QLabel>
#include <QMediaPlayer>
#include <QMenu>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
#include <QtConcurrentRun>

#include <cstdlib>

using namespace Qt::StringLiterals;

namespace {
//! How far the video may drift from the audio before it is moved back in line
constexpr qint64 MaxDriftMs = 1000;
} // namespace

namespace Fooyin::YouTube {
YouTubeVideoController::YouTubeVideoController(PlayerController* playerController, QObject* parent)
    : QObject{parent}
    , m_playerController{playerController}
    , m_player{new QMediaPlayer(this)}
    , m_sink{new QVideoSink(this)}
{
    m_player->setVideoOutput(m_sink);
    QObject::connect(m_sink, &QVideoSink::videoFrameChanged, this, &YouTubeVideoController::showFrame);
    // No audio output: the picture only, fooyin plays the sound
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                     &YouTubeVideoController::trackChanged);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this,
                     &YouTubeVideoController::syncState);
    QObject::connect(m_playerController, &PlayerController::positionMoved, this,
                     [this](uint64_t ms) { syncPosition(ms, true); });
    QObject::connect(m_playerController, &PlayerController::positionChanged, this, [this](uint64_t ms) {
        // Audio is playing: now it is safe to fetch the video without slowing the audio down
        if(ms >= 300 && !m_resolveStarted && !m_videoId.isEmpty()) {
            startResolve();
        }
        syncPosition(ms, false);
    });
    QObject::connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if(status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia) {
            syncState();
            syncPosition(m_playerController->currentPosition(), true);
        }
    });

    trackChanged(m_playerController->currentTrack());
}

YouTubeVideoController::~YouTubeVideoController()
{
    m_stop.request_stop();
    if(m_window) {
        m_window->close();
    }
}

bool YouTubeVideoController::hasVideo() const
{
    return m_hasVideo;
}

QString YouTubeVideoController::title() const
{
    return m_title;
}

void YouTubeVideoController::addSurface(QVideoWidget* surface)
{
    if(surface && !m_surfaces.contains(surface)) {
        m_surfaces.push_back(surface);
        updateOutput();
    }
}

void YouTubeVideoController::removeSurface(QVideoWidget* surface)
{
    m_surfaces.removeAll(surface);
    updateOutput();
}

void YouTubeVideoController::raiseSurface(QVideoWidget* surface)
{
    m_surfaces.removeAll(surface);
    m_surfaces.push_back(surface);
    updateOutput();
}

void YouTubeVideoController::showWindow()
{
    if(!m_window) {
        m_window = new YouTubeVideoWindow();
        QObject::connect(m_window, &YouTubeVideoWindow::closed, this, [this]() {
            m_window = nullptr;
            updateOutput();
        });
    }
    m_window->setWindowTitle(m_title.isEmpty() ? tr("YouTube Video") : m_title);
    m_window->show();
    m_window->raise();
    m_window->activateWindow();
    updateOutput();
}

void YouTubeVideoController::trackChanged(const Track& track)
{
    const Link link = track.isValid() ? parseLink(track.filepath()) : Link{};
    const QString videoId = link.type == LinkType::Video ? link.id : QString{};
    if(videoId == m_videoId) {
        return;
    }

    m_stop.request_stop();
    m_stop = {};

    m_videoId = videoId;
    m_title   = track.isValid() ? track.title() : QString{};
    m_player->stop();
    m_player->setSource(QUrl{});
    if(m_hasVideo) {
        m_hasVideo = false;
        Q_EMIT hasVideoChanged(false);
        updateOutput();
    }
    if(m_window) {
        m_window->setWindowTitle(m_title.isEmpty() ? tr("YouTube Video") : m_title);
    }

    m_resolveStarted = false;
    if(videoId.isEmpty()) {
        return;
    }
    // Already playing (e.g. the panel was created mid-track): fetch the video straight away
    if(m_playerController->playState() == Player::PlayState::Playing && m_playerController->currentPosition() > 0) {
        startResolve();
    }
}

void YouTubeVideoController::startResolve()
{
    if(m_resolveStarted || m_videoId.isEmpty()) {
        return;
    }
    m_resolveStarted = true;

    const QString videoId = m_videoId;
    auto* watcher         = new QFutureWatcher<QString>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, videoId]() {
        watcher->deleteLater();
        streamResolved(videoId, watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([videoId, token = m_stop.get_token()]() {
        QString error;
        return resolveVideoStream(videoId, token, &error);
    }));
}

void YouTubeVideoController::streamResolved(const QString& videoId, const QString& url)
{
    if(videoId != m_videoId || url.isEmpty()) {
        return;
    }

    updateOutput();
    m_player->setSource(QUrl{url});
    m_hasVideo = true;
    Q_EMIT hasVideoChanged(true);
    syncState();
}

void YouTubeVideoController::syncState()
{
    if(!m_hasVideo) {
        return;
    }
    switch(m_playerController->playState()) {
        case Player::PlayState::Playing:
            m_player->play();
            break;
        case Player::PlayState::Paused:
            m_player->pause();
            break;
        case Player::PlayState::Stopped:
            m_player->pause();
            m_player->setPosition(0);
            break;
    }
}

void YouTubeVideoController::syncPosition(uint64_t ms, bool force)
{
    if(!m_hasVideo || !m_player->isSeekable()) {
        return;
    }
    const auto target = static_cast<qint64>(ms);
    if(force || std::llabs(m_player->position() - target) > MaxDriftMs) {
        m_player->setPosition(target);
    }
}

void YouTubeVideoController::updateOutput()
{
    // Clear the surfaces when there is no video, so no stale frame stays on screen; otherwise repeat the last frame
    // for a panel that just became visible (e.g. while paused)
    showFrame(m_hasVideo ? m_lastFrame : QVideoFrame{});
}

void YouTubeVideoController::showFrame(const QVideoFrame& frame)
{
    m_lastFrame = frame;
    for(const auto& surface : std::as_const(m_surfaces)) {
        if(surface && surface->isVisible()) {
            surface->videoSink()->setVideoFrame(frame);
        }
    }
    if(m_window && m_window->isVisible()) {
        m_window->surface()->videoSink()->setVideoFrame(frame);
    }
}

YouTubeVideoWidget::YouTubeVideoWidget(YouTubeVideoController* controller, WidgetProvider* widgetProvider,
                                       QWidget* parent)
    : FyWidget{parent}
    , m_controller{controller}
    , m_stack{new QStackedLayout()}
    , m_artwork{widgetProvider ? widgetProvider->createWidget(u"ArtworkPanel"_s) : nullptr}
    , m_video{new QVideoWidget(this)}
{
    setObjectName(YouTubeVideoWidget::name());

    if(!m_artwork) {
        auto* label = new QLabel(tr("No YouTube video"), this);
        label->setAlignment(Qt::AlignCenter);
        m_artwork = label;
    }
    m_artwork->setParent(this);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(m_stack);
    m_stack->addWidget(m_artwork);
    m_stack->addWidget(m_video);

    if(m_controller) {
        m_controller->addSurface(m_video);
        QObject::connect(m_controller, &YouTubeVideoController::hasVideoChanged, this,
                         &YouTubeVideoWidget::updatePage);
    }
    updatePage();
}

YouTubeVideoWidget::~YouTubeVideoWidget()
{
    if(m_controller) {
        m_controller->removeSurface(m_video);
    }
}

QString YouTubeVideoWidget::name() const
{
    return tr("YouTube Video");
}

QString YouTubeVideoWidget::layoutName() const
{
    return u"YouTubeVideo"_s;
}

void YouTubeVideoWidget::showEvent(QShowEvent* event)
{
    FyWidget::showEvent(event);
    if(m_controller) {
        m_controller->raiseSurface(m_video);
    }
}

void YouTubeVideoWidget::contextMenuEvent(QContextMenuEvent* event)
{
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    auto* popOut = menu->addAction(tr("&Pop-out video player"));
    popOut->setEnabled(m_controller != nullptr);
    QObject::connect(popOut, &QAction::triggered, this, [this]() {
        if(m_controller) {
            m_controller->showWindow();
        }
    });
    menu->popup(event->globalPos());
}

void YouTubeVideoWidget::updatePage()
{
    const bool video = m_controller && m_controller->hasVideo();
    m_stack->setCurrentWidget(video ? static_cast<QWidget*>(m_video) : m_artwork);
}

YouTubeVideoWindow::YouTubeVideoWindow(QWidget* parent)
    : QWidget{parent, Qt::Window}
    , m_video{new QVideoWidget(this)}
{
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName(u"YouTubeVideoWindow"_s);
    resize(960, 540);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_video);

    m_video->setToolTip(tr("Double-click or press F for full screen"));
    m_video->installEventFilter(this);
}

QVideoWidget* YouTubeVideoWindow::surface() const
{
    return m_video;
}

void YouTubeVideoWindow::closeEvent(QCloseEvent* event)
{
    Q_EMIT closed();
    QWidget::closeEvent(event);
}

void YouTubeVideoWindow::keyPressEvent(QKeyEvent* event)
{
    if(event->key() == Qt::Key_F) {
        toggleFullScreen();
        return;
    }
    if(event->key() == Qt::Key_Escape && isFullScreen()) {
        showNormal();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool YouTubeVideoWindow::eventFilter(QObject* watched, QEvent* event)
{
    if(watched == m_video && event->type() == QEvent::MouseButtonDblClick) {
        toggleFullScreen();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void YouTubeVideoWindow::toggleFullScreen()
{
    if(isFullScreen()) {
        showNormal();
    }
    else {
        showFullScreen();
    }
}
} // namespace Fooyin::YouTube

#include "moc_youtubevideo.cpp"
