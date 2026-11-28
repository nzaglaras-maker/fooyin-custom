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
#include <QThreadPool>

#include <functional>
#include <stop_token>

class QComboBox;
class QLabel;
class QLineEdit;
class QMenu;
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
    //! @p what names what is being loaded in the status line (defaults to the link's description)
    void startList(const Link& link, bool append, const QString& what = {});
    void listFinished();
    //! Adds result rows for @p videos and loads their details
    void addRows(const std::vector<VideoInfo>& videos);

    [[nodiscard]] SearchType searchType() const;
    //! How many results a search (and each "More") loads
    [[nodiscard]] int resultCount() const;
    void setResultCount(int count);
    void searchTypeChanged();
    //! Re-runs the search in the input box (not playlist/channel links), e.g. after the filters changed
    void rerunSearch();

    //! Shows the videos of a playlist, album, channel or artist; Back returns to the current results
    void openLink(const Link& link, const QString& title);
    void goBack();
    //! Loads the videos of a playlist/album/channel/artist result, then hands them to @p done
    void loadItemTracks(const VideoInfo& item, std::function<void(const TrackList&, const QString&)> done);
    //! The result shown in @p item, or nullptr
    [[nodiscard]] const VideoInfo* itemInfo(const QTreeWidgetItem* item) const;
    //! The selected playlist/album/channel/artist result when that is the only thing selected
    [[nodiscard]] std::optional<VideoInfo> selectedContainer() const;
    void updateButtons();
    void updateStatus();

    //! Fills every column except "#" from @p video
    void fillRow(QTreeWidgetItem* item, const VideoInfo& video);
    //! Loads full details (likes, upload date, audio...) for @p videos in the background
    void loadDetails(const std::vector<VideoInfo>& videos);
    void applyDetails(const std::vector<VideoInfo>& details);

    //! Hides results that don't contain every word typed in the filter box
    void applyLocalFilter();
    void rebuildFilterMenu();
    void filtersChanged();
    void updateFilterButton();
    void addDownloadActions(QMenu* menu);

    [[nodiscard]] QList<QTreeWidgetItem*> rowsInViewOrder(bool selectedOnly) const;
    //! The results shown in @p rows; only the playable videos unless @p playableOnly is false
    [[nodiscard]] std::vector<VideoInfo> videosForRows(const QList<QTreeWidgetItem*>& rows,
                                                       bool playableOnly = true) const;
    [[nodiscard]] TrackList tracksForRows(bool selectedOnly) const;

    void playSelected();
    void playItem(QTreeWidgetItem* item);
    void addToCurrent();
    void sendToNew();
    void downloadSelected(YouTubeDownloader::Kind kind, const QString& audioFormat = {});
    //! Asks before downloading; true when the user agrees
    [[nodiscard]] bool confirmDownload(const std::vector<VideoInfo>& videos, YouTubeDownloader::Kind kind,
                                       const QString& audioFormat, const QString& folder);
    //! Downloads everything in a playlist/channel/album row into a folder named after it
    void downloadContainer(const VideoInfo& item, YouTubeDownloader::Kind kind, const QString& audioFormat = {});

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

    QToolButton* m_backButton;
    QLineEdit* m_input;
    QPushButton* m_searchButton;
    QComboBox* m_typeBox;
    QToolButton* m_filterButton;
    QLineEdit* m_filterEdit;
    QSplitter* m_splitter;
    QTreeWidget* m_results;
    QTreeWidget* m_downloads;
    QLabel* m_status;
    QPushButton* m_moreButton;
    QPushButton* m_playButton;
    QPushButton* m_addButton;
    QPushButton* m_newPlaylistButton;
    QToolButton* m_downloadButton;
    QComboBox* m_countBox;

    QFutureWatcher<ListResult>* m_watcher;
    std::stop_source m_stop;
    Link m_link;
    bool m_append{false};
    QString m_listTitle;
    std::vector<VideoInfo> m_videos;
    SearchFilters m_filters;
    //! YouTube Music: token for the next page of the current search
    QString m_continuation;
    bool m_moreAvailable{true};

    //! Results shown before a playlist/album/channel/artist was opened
    struct Page
    {
        Link link;
        QString title;
        QString continuation;
        std::vector<VideoInfo> videos;
        QString input;
    };
    std::vector<Page> m_history;
    //! True while a playlist/album/channel/artist is being opened (its page is pushed already)
    bool m_opening{false};
    //! Stops loads started from the results' context menu (e.g. "Play all" on an album)
    std::stop_source m_actionStop;

    QThreadPool m_detailsPool;
    std::stop_source m_detailsStop;
    int m_detailsPending{0};
    //! Last status text set by updateStatus(), so it isn't overwritten after the user did something else
    QString m_autoStatus;
};
} // namespace YouTube
} // namespace Fooyin
