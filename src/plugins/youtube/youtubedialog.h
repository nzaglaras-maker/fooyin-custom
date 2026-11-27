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

#include <QDialog>
#include <QFutureWatcher>

#include <stop_token>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace Fooyin {
class PlaylistInteractor;
class TrackSelectionController;

namespace YouTube {
//! Search YouTube or open a video/playlist/channel link, then play or add the results
class YouTubeDialog : public QDialog
{
    Q_OBJECT

public:
    YouTubeDialog(PlaylistInteractor* playlistInteractor, TrackSelectionController* trackSelection,
                  QWidget* parent = nullptr);
    ~YouTubeDialog() override;

    void setInput(const QString& text);
    void runInput();

    [[nodiscard]] QSize sizeHint() const override;

private:
    void startList(const Link& link, bool append);
    void listFinished();
    void updateButtons();
    [[nodiscard]] TrackList tracksForRows(bool selectedOnly) const;

    void playSelected();
    void playItem(QTreeWidgetItem* item);
    void addToCurrent();
    void sendToNew();

    PlaylistInteractor* m_playlistInteractor;
    TrackSelectionController* m_trackSelection;

    QLineEdit* m_input;
    QPushButton* m_searchButton;
    QTreeWidget* m_results;
    QLabel* m_status;
    QPushButton* m_moreButton;
    QPushButton* m_playButton;
    QPushButton* m_addButton;
    QPushButton* m_newPlaylistButton;

    QFutureWatcher<ListResult>* m_watcher;
    std::stop_source m_stop;
    Link m_link;
    bool m_append{false};
    QString m_listTitle;
    std::vector<VideoInfo> m_videos;
};
} // namespace YouTube
} // namespace Fooyin
