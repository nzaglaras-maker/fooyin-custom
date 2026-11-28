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

#include <gui/fywidget.h>

#include <QPointer>

class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace Fooyin::YouTube {
//! Downloads panel: every YouTube download with a progress bar, and pause, resume and cancel
class YouTubeDownloadsWidget : public FyWidget
{
    Q_OBJECT

public:
    explicit YouTubeDownloadsWidget(YouTubeDownloader* downloader, QWidget* parent = nullptr);

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString layoutName() const override;

private:
    [[nodiscard]] QTreeWidgetItem* row(int id) const;
    [[nodiscard]] QList<int> selectedIds() const;
    void addRow(int id);
    void updateRow(int id);
    void rebuild();
    void updateButtons();
    void showMenu(const QPoint& pos);
    void pauseSelected();
    void resumeSelected();
    void cancelSelected();
    void openFolder(int id);

    QPointer<YouTubeDownloader> m_downloader;
    QTreeWidget* m_list;
    QPushButton* m_pause;
    QPushButton* m_resume;
    QPushButton* m_cancel;
    QPushButton* m_clear;
    QPushButton* m_open;
};
} // namespace Fooyin::YouTube
