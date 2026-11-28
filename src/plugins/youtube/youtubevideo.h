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

#include <gui/fywidget.h>

#include <QPointer>
#include <QVideoFrame>
#include <QWidget>

#include <stop_token>

class QMediaPlayer;
class QVideoSink;
class QStackedLayout;
class QVideoWidget;

namespace Fooyin {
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
    explicit YouTubeVideoController(PlayerController* playerController, QObject* parent = nullptr);
    ~YouTubeVideoController() override;

    [[nodiscard]] bool hasVideo() const;
    [[nodiscard]] QString title() const;

    void addSurface(QVideoWidget* surface);
    void removeSurface(QVideoWidget* surface);
    //! Makes @p surface the one showing the video (e.g. when its panel becomes visible)
    void raiseSurface(QVideoWidget* surface);

    void showWindow();

Q_SIGNALS:
    void hasVideoChanged(bool hasVideo);

private:
    void trackChanged(const Track& track);
    void startResolve();
    void streamResolved(const QString& videoId, const QString& url);
    void syncState();
    void syncPosition(uint64_t ms, bool force);
    void updateOutput();
    void showFrame(const QVideoFrame& frame);

    PlayerController* m_playerController;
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

Q_SIGNALS:
    void closed();

protected:
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void toggleFullScreen();

    QVideoWidget* m_video;
};
} // namespace YouTube
} // namespace Fooyin
