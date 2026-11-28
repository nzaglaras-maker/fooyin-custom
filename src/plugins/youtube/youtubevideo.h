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

#include <gui/fywidget.h>

#include <QPointer>
#include <QElapsedTimer>
#include <QVideoFrame>
#include <QWidget>

#include <stop_token>
#include <unordered_map>

class QLabel;
class QMediaPlayer;
class QNetworkAccessManager;
class QVideoSink;
class QStackedLayout;
class QVideoWidget;

namespace Fooyin {
class DspChainStore;
class PlayerController;
class Track;
class WidgetProvider;

namespace YouTube {
class YouTubeVideoWindow;

/*!
 * Plays the video of the YouTube track that is playing, muted and kept in sync with fooyin's own audio.
 * Every video panel and the pop-up window show the picture at the same time.
 */
class YouTubeVideoController : public QObject
{
    Q_OBJECT

public:
    YouTubeVideoController(PlayerController* playerController, DspChainStore* dspChains, QObject* parent = nullptr);
    ~YouTubeVideoController() override;

    [[nodiscard]] bool hasVideo() const;
    [[nodiscard]] QString title() const;
    //! What the video is doing ("Loading video…", an error...), empty while it plays
    [[nodiscard]] QString status() const;

    void addSurface(QVideoWidget* surface);
    void removeSurface(QVideoWidget* surface);
    //! Makes @p surface the one showing the video (e.g. when its panel becomes visible)
    void raiseSurface(QVideoWidget* surface);

    void showWindow();

    //! Subtitles available for the playing video (loaded on demand)
    [[nodiscard]] const std::vector<SubtitleTrack>& subtitleTracks() const;
    [[nodiscard]] bool subtitleTracksLoaded() const;
    //! Language of the subtitles shown, empty when off
    [[nodiscard]] QString subtitleLanguage() const;
    [[nodiscard]] QString subtitleText() const;
    void setSubtitleLanguage(const QString& language);
    void loadSubtitleTracks();

Q_SIGNALS:
    void hasVideoChanged(bool hasVideo);
    void statusChanged(const QString& status);
    void subtitleTextChanged(const QString& text);
    void subtitleTracksChanged();

private:
    void trackChanged(const Track& track);
    void startResolve();
    void streamResolved(const QString& videoId, const QString& url, const QString& error);
    void setStatus(const QString& status);
    void playerFailed(const QString& error);
    void syncState();
    void syncPosition(uint64_t ms, bool force);
    void updateOutput();
    void showFrame(const QVideoFrame& frame);
    void applySubtitleLanguage();
    void updateSubtitleText(qint64 positionMs);
    void measureRate(uint64_t ms);
    void updateDspTempo();
    void setBaseRate(double rate);
    void resetRate();

    PlayerController* m_playerController;
    DspChainStore* m_dspChains;
    //! Tempo/pitch DSP settings changed live (e.g. while a slider moves) but not saved to the chain yet
    std::unordered_map<uint64_t, QByteArray> m_liveDspSettings;
    QMediaPlayer* m_player;
    //! The player renders here; every panel and the pop-up get a copy of each frame
    QVideoSink* m_sink;
    QVideoFrame m_lastFrame;
    QList<QPointer<QVideoWidget>> m_surfaces;
    QPointer<YouTubeVideoWindow> m_window;
    QString m_videoId;
    QString m_title;
    bool m_hasVideo{false};
    //! The video is looked up once the audio has started, so it never delays the audio
    bool m_resolveStarted{false};
    //! Retrying with the single-file MP4 after the preferred stream would not play
    bool m_compatible{false};
    QString m_status;

    QNetworkAccessManager* m_network;
    std::vector<SubtitleTrack> m_subtitleTracks;
    bool m_subtitleTracksLoaded{false};
    bool m_subtitleTracksLoading{false};
    QString m_subtitleLanguage;
    std::vector<SubtitleCue> m_cues;
    QString m_subtitleText;

    //! Speed the audio is playing at (Rubber Band/SoundTouch tempo); the video follows it. Read from the DSP chain,
    //! or measured from the audio position when the chain is not available
    double m_baseRate{1.0};
    QElapsedTimer m_rateClock;
    qint64 m_rateStartPos{-1};
    std::stop_source m_stop;
};

//! Video panel: the video of the playing YouTube track, or the artwork for anything else
class YouTubeVideoWidget : public FyWidget
{
    Q_OBJECT

public:
    YouTubeVideoWidget(YouTubeVideoController* controller, WidgetProvider* widgetProvider, QWidget* parent = nullptr);
    ~YouTubeVideoWidget() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

protected:
    void showEvent(QShowEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void updatePage();

    QPointer<YouTubeVideoController> m_controller;
    QLabel* m_status;
    QLabel* m_subtitle;
    QStackedLayout* m_stack;
    QWidget* m_artwork;
    QVideoWidget* m_video;
};

//! Pop-up video player (double-click or F toggles full screen)
class YouTubeVideoWindow : public QWidget
{
    Q_OBJECT

public:
    explicit YouTubeVideoWindow(QWidget* parent = nullptr);

    [[nodiscard]] QVideoWidget* surface() const;
    void setSubtitle(const QString& text);

Q_SIGNALS:
    void closed();

protected:
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void toggleFullScreen();

    QVideoWidget* m_video;
    QLabel* m_subtitle;
};
} // namespace YouTube
} // namespace Fooyin
