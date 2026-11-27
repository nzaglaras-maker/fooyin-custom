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

#include <QDialog>

class QLabel;
class QProgressBar;
class QPushButton;

namespace Fooyin {
class PlaylistImportQueue;

//! Non-modal window showing playlist import progress with Pause/Resume and Stop.
class PlaylistImportDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PlaylistImportDialog(PlaylistImportQueue* queue, QWidget* parent = nullptr);

private:
    void updateView();

    PlaylistImportQueue* m_queue;
    QLabel* m_status;
    QLabel* m_playlist;
    QProgressBar* m_playlistProgress;
    QLabel* m_overall;
    QProgressBar* m_overallProgress;
    QLabel* m_file;
    QPushButton* m_pauseResume;
    QPushButton* m_stop;
};
} // namespace Fooyin
