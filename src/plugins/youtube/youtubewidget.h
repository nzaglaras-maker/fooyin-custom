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

#include "youtubedownloader.h"
#include "youtubeutils.h"

#include <gui/fywidget.h>

#include <QFutureWatcher>
#include <QPointer>

#include <stop_token>

class QLabel;
class QLineEdit;
class QPushButton;
class QSplitter;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace Fooyin {
class PlaylistInteractor;
class TrackSelectionController;

namespace YouTube {
/*!
 * Search YouTube or open a video/playlist/channel link, then play, add or download the results.
 * Lives in the layout (e.g. as a tab), or in a standalone window.
 */
class YouTubeWidget : public FyWidget
{
    Q_OBJECT

public:
    YouTubeWidget(PlaylistInteractor* playlistInteractor, TrackSelectionController* trackSelection,
                  YouTubeDownloader* downloader, QWidget* parent = nullptr);
    ~YouTubeWidget() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

    void saveLayoutData(QJsonObject& layout) override;
    void loadLayoutData(const QJsonObject& layout) override;

    void setInput(const QString& text);
    void runInput();
    void focusSearch();

private:
    void startList(const Link& link, bool append);
    void listFinished();
    void updateButtons();

    [[nodiscard]] QList<QTreeWidgetItem*> rowsInViewOrder(bool selectedOnly) const;
    [[nodiscard]] std::vector<VideoInfo> videosForRows(const QList<QTreeWidgetItem*>& rows) const;
    [[nodiscard]] TrackList tracksForRows(bool selectedOnly) const;

    void playSelected();
    void playItem(QTreeWidgetItem* item);
    void addToCurrent();
    void sendToNew();
    void downloadSelected(YouTubeDownloader::Kind kind);

    void showResultsMenu(const QPoint& pos);
    void showHeaderMenu(const QPoint& pos);
    void showDownloadsMenu(const QPoint& pos);

    void addDownloadRow(int id);
    void updateDownloadRow(int id);
    void rebuildDownloads();
    [[nodiscard]] QTreeWidgetItem* downloadRow(int id) const;
    void downloadFinished(int id);

    PlaylistInteractor* m_playlistInteractor;
    TrackSelectionController* m_trackSelection;
    QPointer<YouTubeDownloader> m_downloader;

    QLineEdit* m_input;
    QPushButton* m_searchButton;
    QSplitter* m_splitter;
    QTreeWidget* m_results;
    QTreeWidget* m_downloads;
    QLabel* m_status;
    QPushButton* m_moreButton;
    QPushButton* m_playButton;
    QPushButton* m_addButton;
    QPushButton* m_newPlaylistButton;
    QToolButton* m_downloadButton;

    QFutureWatcher<ListResult>* m_watcher;
    std::stop_source m_stop;
    Link m_link;
    bool m_append{false};
    QString m_listTitle;
    std::vector<VideoInfo> m_videos;
};
} // namespace YouTube
} // namespace Fooyin
