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
#include <core/engine/dsp/dspchainstore.h>
#include <core/engine/enginedefs.h>
#include <gui/widgetprovider.h>

#include <QAction>
#include <QActionGroup>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QDataStream>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QLabel>
#include <QLoggingCategory>
#include <QMediaPlayer>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QMenu>
#include <QStackedLayout>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
#include <QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <cstdlib>

Q_DECLARE_LOGGING_CATEGORY(YOUTUBE)

using namespace Qt::StringLiterals;

namespace {
//! Beyond this the video jumps back in line with the audio
constexpr qint64 MaxDriftMs = 1500;
//! Beyond this the video speeds up or slows down slightly to catch up
constexpr qint64 CatchUpDriftMs = 80;
//! Within this the video is in sync again (back to normal speed)
constexpr qint64 InSyncDriftMs = 30;

/*!
 * How much a DSP in the chain speeds the track up (1.0 for none): Rubber Band's tempo, SoundTouch's tempo and rate.
 * Reads the same settings format the DSPs save (version, then the speed as a double).
 */
double dspSpeedFactor(const QString& id, const QByteArray& settings)
{
    const bool speedDsp = id == "fooyin.dsp.rubberband"_L1 || id == "fooyin.dsp.soundtouch.tempo"_L1
                       || id == "fooyin.dsp.soundtouch.rate"_L1;
    if(!speedDsp || settings.isEmpty()) {
        return 1.0;
    }
    QDataStream stream{settings};
    stream.setVersion(QDataStream::Qt_6_0);
    quint32 version{0};
    double speed{1.0};
    stream >> version >> speed;
    if(stream.status() != QDataStream::Ok || version != 1 || !std::isfinite(speed)) {
        return 1.0;
    }
    return std::clamp(speed, 0.25, 4.0);
}
} // namespace

namespace Fooyin::YouTube {
YouTubeVideoController::YouTubeVideoController(PlayerController* playerController, DspChainStore* dspChains,
                                               QObject* parent)
    : QObject{parent}
    , m_playerController{playerController}
    , m_dspChains{dspChains}
    , m_player{new QMediaPlayer(this)}
    , m_sink{new QVideoSink(this)}
    , m_network{new QNetworkAccessManager(this)}
{
    QObject::connect(m_player, &QMediaPlayer::positionChanged, this, &YouTubeVideoController::updateSubtitleText);
    m_player->setVideoOutput(m_sink);
    QObject::connect(m_sink, &QVideoSink::videoFrameChanged, this, &YouTubeVideoController::showFrame);
    // No audio output: the picture only, fooyin plays the sound
    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                     &YouTubeVideoController::trackChanged);
    QObject::connect(m_playerController, &PlayerController::playStateChanged, this, [this]() {
        resetRate();
        syncState();
    });
    QObject::connect(m_playerController, &PlayerController::positionMoved, this, [this](uint64_t ms) {
        resetRate();
        syncPosition(ms, true);
    });
    QObject::connect(m_playerController, &PlayerController::positionChanged, this, [this](uint64_t ms) {
        // Audio is playing: now it is safe to fetch the video without slowing the audio down
        if(ms >= 300 && !m_resolveStarted && !m_videoId.isEmpty()) {
            startResolve();
        }
        measureRate(ms);
        syncPosition(ms, false);
    });
    QObject::connect(m_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
        if(status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia) {
            setStatus({});
            syncState();
            syncPosition(m_playerController->currentPosition(), true);
        }
        else if(status == QMediaPlayer::InvalidMedia) {
            playerFailed(tr("the video could not be decoded"));
        }
    });
    QObject::connect(m_player, &QMediaPlayer::errorOccurred, this,
                     [this](QMediaPlayer::Error /*error*/, const QString& message) { playerFailed(message); });

    if(m_dspChains) {
        // Follow the tempo DSPs directly, so the video changes speed the moment the audio does
        QObject::connect(m_dspChains, &DspChainStore::activeChainChanged, this, [this]() {
            m_liveDspSettings.clear();
            updateDspTempo();
        });
        QObject::connect(m_dspChains, &DspChainStore::liveDspSettingsChanged, this,
                         [this](Engine::DspChainScope /*scope*/, uint64_t instanceId, const QByteArray& settings) {
                             m_liveDspSettings[instanceId] = settings;
                             updateDspTempo();
                         });
        QObject::connect(m_dspChains, &DspChainStore::dspEnabledChanged, this, &YouTubeVideoController::updateDspTempo);
        updateDspTempo();
    }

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

QString YouTubeVideoController::status() const
{
    return m_status;
}

void YouTubeVideoController::setStatus(const QString& status)
{
    if(status != m_status) {
        m_status = status;
        Q_EMIT statusChanged(status);
    }
}

void YouTubeVideoController::playerFailed(const QString& error)
{
    if(m_videoId.isEmpty()) {
        return;
    }
    qCWarning(YOUTUBE) << "YouTube video: playback failed for" << m_videoId << (m_compatible ? "(compatible)" : "")
                       << error;
    if(!m_compatible) {
        // Try the plain MP4 that every video backend can play
        m_compatible     = true;
        m_resolveStarted = false;
        m_player->stop();
        m_player->setSource(QUrl{});
        if(m_hasVideo) {
            m_hasVideo = false;
            Q_EMIT hasVideoChanged(false);
        }
        startResolve();
        return;
    }
    setStatus(tr("Video unavailable: %1").arg(error.isEmpty() ? tr("playback failed") : error));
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
    m_window->setSubtitle(m_subtitleText);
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
    m_compatible     = false;
    resetRate();
    m_subtitleTracks.clear();
    m_subtitleTracksLoaded  = false;
    m_subtitleTracksLoading = false;
    m_subtitleLanguage      = config().subtitleLanguage;
    m_cues.clear();
    updateSubtitleText(0);
    Q_EMIT subtitleTracksChanged();
    if(videoId.isEmpty()) {
        setStatus({});
        return;
    }
    setStatus(tr("The video loads once the audio has started…"));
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

    setStatus(tr("Loading video…"));
    if(!m_subtitleLanguage.isEmpty()) {
        loadSubtitleTracks();
    }
    const QString videoId = m_videoId;
    using Result          = std::pair<QString, QString>;
    auto* watcher         = new QFutureWatcher<Result>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, videoId]() {
        watcher->deleteLater();
        const Result result = watcher->result();
        streamResolved(videoId, result.first, result.second);
    });
    watcher->setFuture(QtConcurrent::run([videoId, compatible = m_compatible, token = m_stop.get_token()]() {
        QString error;
        QString url = resolveVideoStream(videoId, token, &error, compatible);
        return Result{url, error};
    }));
}

void YouTubeVideoController::streamResolved(const QString& videoId, const QString& url, const QString& error)
{
    if(videoId != m_videoId) {
        return;
    }
    if(url.isEmpty()) {
        qCWarning(YOUTUBE) << "YouTube video: could not get a stream for" << videoId << error;
        setStatus(tr("Video unavailable: %1").arg(error.isEmpty() ? tr("no video stream found") : error));
        return;
    }
    qCInfo(YOUTUBE) << "YouTube video: playing" << videoId << (m_compatible ? "(compatible MP4)" : "");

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

    // Where the picture should be: the audio position, moved by the user's video delay setting
    const qint64 target = std::max<qint64>(0, static_cast<qint64>(ms) - config().videoSyncOffsetMs);
    const qint64 drift  = m_player->position() - target;

    if(force || std::llabs(drift) > MaxDriftMs) {
        // Far off (or a seek): jump straight there
        m_player->setPosition(target);
        m_player->setPlaybackRate(m_baseRate);
        return;
    }

    // Close: nudge the speed so the picture catches up (or waits) without a visible jump
    if(std::llabs(drift) > CatchUpDriftMs) {
        m_player->setPlaybackRate(m_baseRate * (drift > 0 ? 0.9 : 1.1));
    }
    else if(std::llabs(drift) < InSyncDriftMs && !qFuzzyCompare(m_player->playbackRate(), m_baseRate)) {
        m_player->setPlaybackRate(m_baseRate);
    }
}

void YouTubeVideoController::resetRate()
{
    m_rateStartPos = -1;
}

void YouTubeVideoController::measureRate(uint64_t ms)
{
    if(m_dspChains) {
        return; // The speed comes from the DSP chain
    }
    if(m_playerController->playState() != Player::PlayState::Playing) {
        m_rateStartPos = -1;
        return;
    }
    const auto pos = static_cast<qint64>(ms);
    if(m_rateStartPos < 0 || pos < m_rateStartPos) {
        m_rateStartPos = pos;
        m_rateClock.restart();
        return;
    }
    const qint64 elapsed = m_rateClock.elapsed();
    if(elapsed < 2000) {
        return;
    }
    // How fast the track position moves against the clock: 1.0 normally, e.g. 1.36 with Rubber Band at 1.36x
    const double rate = static_cast<double>(pos - m_rateStartPos) / static_cast<double>(elapsed);
    m_rateStartPos    = pos;
    m_rateClock.restart();
    if(rate < 0.2 || rate > 4.5) {
        return;
    }
    setBaseRate(std::round(rate * 20.0) / 20.0); // steps of 0.05
}

void YouTubeVideoController::updateDspTempo()
{
    if(!m_dspChains) {
        return;
    }
    double speed{1.0};
    const Engine::DspChains chains = m_dspChains->activeChain();
    for(const Engine::DspChain* chain : {&chains.perTrackChain, &chains.masterChain}) {
        for(const Engine::DspDefinition& dsp : *chain) {
            if(!dsp.enabled) {
                continue;
            }
            const auto live = m_liveDspSettings.find(dsp.instanceId);
            speed *= dspSpeedFactor(dsp.id, live != m_liveDspSettings.end() ? live->second : dsp.settings);
        }
    }
    setBaseRate(std::clamp(speed, 0.25, 4.0));
}

void YouTubeVideoController::setBaseRate(double rate)
{
    if(qFuzzyCompare(rate, m_baseRate)) {
        return;
    }
    qCDebug(YOUTUBE) << "YouTube video: following playback speed" << rate;
    m_baseRate = rate;
    if(m_hasVideo) {
        m_player->setPlaybackRate(m_baseRate);
    }
}

const std::vector<SubtitleTrack>& YouTubeVideoController::subtitleTracks() const
{
    return m_subtitleTracks;
}

bool YouTubeVideoController::subtitleTracksLoaded() const
{
    return m_subtitleTracksLoaded;
}

QString YouTubeVideoController::subtitleLanguage() const
{
    return m_subtitleLanguage;
}

QString YouTubeVideoController::subtitleText() const
{
    return m_subtitleText;
}

void YouTubeVideoController::setSubtitleLanguage(const QString& language)
{
    m_subtitleLanguage = language;
    m_cues.clear();
    updateSubtitleText(0);
    if(language.isEmpty()) {
        return;
    }
    if(m_subtitleTracksLoaded) {
        applySubtitleLanguage();
    }
    else {
        loadSubtitleTracks();
    }
}

void YouTubeVideoController::loadSubtitleTracks()
{
    if(m_videoId.isEmpty() || m_subtitleTracksLoaded || m_subtitleTracksLoading) {
        return;
    }
    m_subtitleTracksLoading = true;

    const QString videoId = m_videoId;
    using Tracks          = std::vector<SubtitleTrack>;
    auto* watcher         = new QFutureWatcher<Tracks>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, videoId]() {
        watcher->deleteLater();
        if(videoId != m_videoId) {
            return;
        }
        m_subtitleTracks        = watcher->result();
        m_subtitleTracksLoaded  = true;
        m_subtitleTracksLoading = false;
        Q_EMIT subtitleTracksChanged();
        applySubtitleLanguage();
    });
    watcher->setFuture(QtConcurrent::run([videoId, token = m_stop.get_token()]() {
        QString error;
        auto tracks = fetchSubtitleTracks(videoId, token, &error);
        if(!error.isEmpty()) {
            qCWarning(YOUTUBE) << "YouTube video: could not list subtitles for" << videoId << error;
        }
        return tracks;
    }));
}

void YouTubeVideoController::applySubtitleLanguage()
{
    if(m_subtitleLanguage.isEmpty() || m_subtitleTracks.empty()) {
        return;
    }

    // Exact language first, then the same base language (en for en-GB); uploaded subtitles before auto captions
    const SubtitleTrack* chosen{nullptr};
    const QString wanted = m_subtitleLanguage;
    const QString base   = wanted.section(u'-', 0, 0);
    for(const int pass : {0, 1}) {
        for(const SubtitleTrack& track : m_subtitleTracks) {
            const bool match = wanted == "*"_L1 || track.language == wanted
                            || (pass == 1 && track.language.section(u'-', 0, 0) == base);
            if(match) {
                chosen = &track;
                break;
            }
        }
        if(chosen) {
            break;
        }
    }
    if(!chosen || chosen->url.isEmpty()) {
        return;
    }

    const QString videoId = m_videoId;
    QNetworkReply* reply  = m_network->get(QNetworkRequest{QUrl{chosen->url}});
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, videoId]() {
        reply->deleteLater();
        if(videoId != m_videoId || reply->error() != QNetworkReply::NoError) {
            if(reply->error() != QNetworkReply::NoError) {
                qCWarning(YOUTUBE) << "YouTube video: could not download subtitles:" << reply->errorString();
            }
            return;
        }
        m_cues = parseWebVtt(reply->readAll());
        updateSubtitleText(m_player->position());
    });
}

void YouTubeVideoController::updateSubtitleText(qint64 positionMs)
{
    QString text;
    if(!m_subtitleLanguage.isEmpty()) {
        // Cues are in order; show the latest one that covers the position
        for(auto it = m_cues.crbegin(); it != m_cues.crend(); ++it) {
            if(it->startMs <= positionMs && positionMs < it->endMs) {
                text = it->text;
                break;
            }
        }
    }
    if(text != m_subtitleText) {
        m_subtitleText = text;
        Q_EMIT subtitleTextChanged(text);
        if(m_window) {
            m_window->setSubtitle(text);
        }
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
    , m_status{new QLabel(this)}
    , m_subtitle{new QLabel(this)}
    , m_stack{new QStackedLayout()}
    , m_artwork{widgetProvider ? widgetProvider->createWidget(u"ArtworkPanel"_s) : nullptr}
    , m_video{new QVideoWidget(this)}
{
    setObjectName(YouTubeVideoWidget::name());
    m_status->setAlignment(Qt::AlignCenter);
    m_status->setWordWrap(true);
    m_status->setVisible(false);
    m_subtitle->setAlignment(Qt::AlignCenter);
    m_subtitle->setWordWrap(true);
    m_subtitle->setStyleSheet(u"QLabel { background: black; color: white; padding: 4px; font-size: 15px; }"_s);
    m_subtitle->setVisible(false);

    if(!m_artwork) {
        auto* label = new QLabel(tr("No YouTube video"), this);
        label->setAlignment(Qt::AlignCenter);
        m_artwork = label;
    }
    m_artwork->setParent(this);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(m_stack, 1);
    layout->addWidget(m_subtitle);
    layout->addWidget(m_status);
    m_stack->addWidget(m_artwork);
    m_stack->addWidget(m_video);

    if(m_controller) {
        m_controller->addSurface(m_video);
        QObject::connect(m_controller, &YouTubeVideoController::hasVideoChanged, this,
                         &YouTubeVideoWidget::updatePage);
        QObject::connect(m_controller, &YouTubeVideoController::statusChanged, this,
                         &YouTubeVideoWidget::updatePage);
        QObject::connect(m_controller, &YouTubeVideoController::subtitleTextChanged, this,
                         [this](const QString& text) {
                             m_subtitle->setText(text);
                             m_subtitle->setVisible(!text.isEmpty() && m_controller && m_controller->hasVideo());
                         });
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
    if(m_controller && m_controller->hasVideo()) {
        auto* subtitles = menu->addMenu(tr("&Subtitles"));
        auto* group     = new QActionGroup(subtitles);
        const QString current = m_controller->subtitleLanguage();
        auto* off = subtitles->addAction(tr("Off"));
        off->setCheckable(true);
        off->setChecked(current.isEmpty());
        group->addAction(off);
        QObject::connect(off, &QAction::triggered, this, [this]() {
            if(m_controller) {
                m_controller->setSubtitleLanguage({});
            }
        });
        if(!m_controller->subtitleTracksLoaded()) {
            QObject::connect(subtitles->addAction(tr("Find subtitles…")), &QAction::triggered, this, [this]() {
                if(m_controller) {
                    m_controller->loadSubtitleTracks();
                }
            });
        }
        else if(m_controller->subtitleTracks().empty()) {
            subtitles->addAction(tr("None available"))->setEnabled(false);
        }
        for(const SubtitleTrack& track : m_controller->subtitleTracks()) {
            auto* action = subtitles->addAction(track.automatic ? tr("%1 (auto-generated)").arg(track.name)
                                                                : track.name);
            action->setCheckable(true);
            action->setChecked(track.language == current);
            group->addAction(action);
            QObject::connect(action, &QAction::triggered, this, [this, language = track.language]() {
                if(m_controller) {
                    m_controller->setSubtitleLanguage(language);
                }
            });
        }
    }
    menu->popup(event->globalPos());
}

void YouTubeVideoWidget::updatePage()
{
    const bool video = m_controller && m_controller->hasVideo();
    m_stack->setCurrentWidget(video ? static_cast<QWidget*>(m_video) : m_artwork);
    const QString status = m_controller ? m_controller->status() : QString{};
    m_status->setText(status);
    m_status->setVisible(!status.isEmpty());
    m_subtitle->setVisible(video && !m_subtitle->text().isEmpty());
}

YouTubeVideoWindow::YouTubeVideoWindow(QWidget* parent)
    : QWidget{parent, Qt::Window}
    , m_video{new QVideoWidget(this)}
    , m_subtitle{new QLabel(this)}
{
    m_subtitle->setAlignment(Qt::AlignCenter);
    m_subtitle->setWordWrap(true);
    m_subtitle->setStyleSheet(u"QLabel { background: black; color: white; padding: 6px; font-size: 20px; }"_s);
    m_subtitle->setVisible(false);
    setAttribute(Qt::WA_DeleteOnClose);
    setObjectName(u"YouTubeVideoWindow"_s);
    resize(960, 540);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_video, 1);
    layout->addWidget(m_subtitle);

    m_video->setToolTip(tr("Double-click or press F for full screen"));
    m_video->installEventFilter(this);
}

QVideoWidget* YouTubeVideoWindow::surface() const
{
    return m_video;
}

void YouTubeVideoWindow::setSubtitle(const QString& text)
{
    m_subtitle->setText(text);
    m_subtitle->setVisible(!text.isEmpty());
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
