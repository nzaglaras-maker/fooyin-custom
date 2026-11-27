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

#include "playlistimportdialog.h"

#include "playlistimportqueue.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin {
namespace {
int percent(qint64 done, qint64 total)
{
    return total > 0 ? static_cast<int>(std::clamp<qint64>(done * 100 / total, 0, 100)) : 0;
}
} // namespace

PlaylistImportDialog::PlaylistImportDialog(PlaylistImportQueue* queue, QWidget* parent)
    : QDialog{parent}
    , m_queue{queue}
    , m_status{new QLabel(this)}
    , m_playlist{new QLabel(this)}
    , m_playlistProgress{new QProgressBar(this)}
    , m_overall{new QLabel(this)}
    , m_overallProgress{new QProgressBar(this)}
    , m_file{new QLabel(this)}
    , m_pauseResume{new QPushButton(this)}
    , m_stop{new QPushButton(tr("Stop"), this)}
{
    setWindowTitle(tr("Playlist Import"));
    setModal(false);
    setMinimumWidth(520);

    QFont bold{m_status->font()};
    bold.setBold(true);
    m_status->setFont(bold);
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_file->setWordWrap(true);
    m_file->setMinimumHeight(m_file->fontMetrics().height() * 2);

    auto* buttons = new QDialogButtonBox(this);
    buttons->addButton(m_pauseResume, QDialogButtonBox::ActionRole);
    buttons->addButton(m_stop, QDialogButtonBox::DestructiveRole);
    auto* hide = buttons->addButton(tr("Hide"), QDialogButtonBox::RejectRole);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_status);
    layout->addSpacing(4);
    layout->addWidget(m_playlist);
    layout->addWidget(m_playlistProgress);
    layout->addWidget(m_overall);
    layout->addWidget(m_overallProgress);
    layout->addWidget(m_file);
    layout->addWidget(buttons);

    QObject::connect(m_pauseResume, &QPushButton::clicked, this, [this]() {
        if(m_queue->state() == PlaylistImportQueue::State::Running) {
            m_queue->pause();
        }
        else {
            m_queue->resume();
        }
    });
    QObject::connect(m_stop, &QPushButton::clicked, this, [this]() {
        const auto answer = QMessageBox::question(
            this, tr("Stop Import"),
            tr("Stop importing and forget the remaining playlists?\n\n"
               "Tracks already imported stay in their playlists. Use Pause instead if you want to continue later."));
        if(answer == QMessageBox::Yes) {
            m_queue->stop();
        }
    });
    QObject::connect(hide, &QPushButton::clicked, this, &QDialog::hide);
    QObject::connect(m_queue, &PlaylistImportQueue::changed, this, &PlaylistImportDialog::updateView);

    updateView();
}

void PlaylistImportDialog::updateView()
{
    const QLocale locale;
    const auto& entries = m_queue->entries();
    const int done      = m_queue->completedPlaylists();
    const int total     = done + static_cast<int>(entries.size());

    switch(m_queue->state()) {
        case PlaylistImportQueue::State::Running:
            m_status->setText(tr("Importing playlists…"));
            m_pauseResume->setText(tr("Pause"));
            break;
        case PlaylistImportQueue::State::Paused:
            m_status->setText(tr("Paused. Progress is saved; you can close fooyin and resume later."));
            m_pauseResume->setText(tr("Resume"));
            break;
        case PlaylistImportQueue::State::Idle:
            m_status->setText(entries.empty() ? tr("Import finished.") : tr("Stopped."));
            m_pauseResume->setText(tr("Resume"));
            break;
    }

    m_pauseResume->setEnabled(!entries.empty());
    m_stop->setEnabled(!entries.empty());

    if(entries.empty()) {
        m_playlist->setText(tr("No playlists waiting."));
        m_playlistProgress->setValue(done > 0 ? 100 : 0);
        m_overall->setText(done > 0 ? (done == 1 ? tr("1 playlist imported.") : tr("%1 playlists imported.").arg(done)) : QString{});
        m_overallProgress->setValue(done > 0 ? 100 : 0);
        m_file->clear();
        return;
    }

    const auto& current = entries.front();
    m_playlist->setText(tr("Playlist %1 of %2: %3 (%4 / %5 entries)")
                            .arg(done + 1)
                            .arg(total)
                            .arg(current.name, locale.toString(std::min(current.next, current.total)),
                                 locale.toString(current.total)));
    m_playlistProgress->setValue(percent(current.next, current.total));

    const qint64 overallTotal = m_queue->totalEntries();
    const qint64 overallDone  = m_queue->importedEntries();
    m_overall->setText(tr("Remaining playlists: %1 / %2 entries read")
                           .arg(locale.toString(overallDone), locale.toString(overallTotal)));
    m_overallProgress->setValue(percent(overallDone, overallTotal));

    if(m_queue->state() == PlaylistImportQueue::State::Running && !m_queue->currentFile().isEmpty()) {
        m_file->setText(m_queue->currentFile());
    }
    else if(m_queue->state() != PlaylistImportQueue::State::Running) {
        m_file->clear();
    }
}
} // namespace Fooyin
