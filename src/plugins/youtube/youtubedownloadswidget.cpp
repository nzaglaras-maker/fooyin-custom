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

#include "youtubedownloadswidget.h"

#include "youtubeutils.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace {
constexpr int JobIdRole = Qt::UserRole + 1;

enum Column : uint8_t
{
    Title = 0,
    Type,
    Progress,
    Speed,
    TimeLeft,
    Status,
};
} // namespace

namespace Fooyin::YouTube {
YouTubeDownloadsWidget::YouTubeDownloadsWidget(YouTubeDownloader* downloader, QWidget* parent)
    : FyWidget{parent}
    , m_downloader{downloader}
    , m_list{new QTreeWidget(this)}
    , m_pause{new QPushButton(tr("&Pause"), this)}
    , m_resume{new QPushButton(tr("&Resume"), this)}
    , m_cancel{new QPushButton(tr("&Cancel"), this)}
    , m_clear{new QPushButton(tr("Clear &finished"), this)}
    , m_open{new QPushButton(tr("&Open folder"), this)}
{
    setObjectName(YouTubeDownloadsWidget::name());

    m_list->setObjectName(u"YouTubeDownloadsList"_s);
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setHeaderLabels({tr("Download"), tr("Type"), tr("Progress"), tr("Speed"), tr("Time left"), tr("Status")});
    auto* header = m_list->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(Column::Title, QHeaderView::Stretch);
    header->setSectionResizeMode(Column::Type, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(Column::Progress, QHeaderView::Interactive);
    header->resizeSection(Column::Progress, 160);
    header->setSectionResizeMode(Column::Speed, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(Column::TimeLeft, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(Column::Status, QHeaderView::Interactive);
    header->resizeSection(Column::Status, 140);

    m_pause->setToolTip(tr("Pause the selected downloads (they continue where they stopped when resumed)"));
    m_resume->setToolTip(tr("Resume the selected paused downloads"));
    m_cancel->setToolTip(tr("Cancel the selected downloads"));
    m_clear->setToolTip(tr("Remove finished, failed and cancelled downloads from the list"));
    m_open->setToolTip(tr("Show the selected download in its folder"));

    auto* buttons = new QHBoxLayout();
    buttons->addWidget(m_pause);
    buttons->addWidget(m_resume);
    buttons->addWidget(m_cancel);
    buttons->addStretch();
    buttons->addWidget(m_open);
    buttons->addWidget(m_clear);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_list, 1);
    layout->addLayout(buttons);

    QObject::connect(m_pause, &QPushButton::clicked, this, &YouTubeDownloadsWidget::pauseSelected);
    QObject::connect(m_resume, &QPushButton::clicked, this, &YouTubeDownloadsWidget::resumeSelected);
    QObject::connect(m_cancel, &QPushButton::clicked, this, &YouTubeDownloadsWidget::cancelSelected);
    QObject::connect(m_clear, &QPushButton::clicked, this, [this]() {
        if(m_downloader) {
            m_downloader->clearFinished();
        }
    });
    QObject::connect(m_open, &QPushButton::clicked, this, [this]() {
        if(const auto ids = selectedIds(); !ids.isEmpty()) {
            openFolder(ids.constFirst());
        }
    });
    QObject::connect(m_list, &QTreeWidget::itemSelectionChanged, this, &YouTubeDownloadsWidget::updateButtons);
    QObject::connect(m_list, &QWidget::customContextMenuRequested, this, &YouTubeDownloadsWidget::showMenu);
    QObject::connect(m_list, &QTreeWidget::itemDoubleClicked, this,
                     [this](QTreeWidgetItem* item) { openFolder(item->data(0, JobIdRole).toInt()); });

    if(m_downloader) {
        QObject::connect(m_downloader, &YouTubeDownloader::jobAdded, this, &YouTubeDownloadsWidget::addRow);
        QObject::connect(m_downloader, &YouTubeDownloader::jobChanged, this, [this](int id) {
            updateRow(id);
            updateButtons();
        });
        QObject::connect(m_downloader, &YouTubeDownloader::jobsCleared, this, &YouTubeDownloadsWidget::rebuild);
    }

    rebuild();
}

QString YouTubeDownloadsWidget::name() const
{
    return tr("YouTube Downloads");
}

QString YouTubeDownloadsWidget::layoutName() const
{
    return u"YouTubeDownloads"_s;
}

QTreeWidgetItem* YouTubeDownloadsWidget::row(int id) const
{
    for(int i{0}; i < m_list->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_list->topLevelItem(i);
        if(item->data(0, JobIdRole).toInt() == id) {
            return item;
        }
    }
    return nullptr;
}

QList<int> YouTubeDownloadsWidget::selectedIds() const
{
    QList<int> ids;
    for(const QTreeWidgetItem* item : m_list->selectedItems()) {
        ids.push_back(item->data(0, JobIdRole).toInt());
    }
    return ids;
}

void YouTubeDownloadsWidget::addRow(int id)
{
    if(!m_downloader || row(id)) {
        return;
    }
    const auto* job = m_downloader->job(id);
    if(!job) {
        return;
    }

    auto* item = new QTreeWidgetItem(m_list);
    item->setData(0, JobIdRole, id);
    item->setText(Column::Title, job->title);

    QString type = tr("Video");
    if(job->kind == YouTubeDownloader::Kind::Audio) {
        const QString format = job->audioFormat.isEmpty() ? config().audioFormat.trimmed().toLower() : job->audioFormat;
        type                 = (format.isEmpty() || format == "best"_L1) ? tr("Audio") : format.toUpper();
    }
    item->setText(Column::Type, type);

    auto* bar = new QProgressBar(m_list);
    bar->setRange(0, 1000);
    bar->setTextVisible(true);
    bar->setMaximumHeight(m_list->fontMetrics().height() + 4);
    m_list->setItemWidget(item, Column::Progress, bar);

    updateRow(id);
    updateButtons();
}

void YouTubeDownloadsWidget::updateRow(int id)
{
    if(!m_downloader) {
        return;
    }
    const auto* job       = m_downloader->job(id);
    QTreeWidgetItem* item = row(id);
    if(!job || !item) {
        return;
    }

    using State = YouTubeDownloader::State;
    if(auto* bar = qobject_cast<QProgressBar*>(m_list->itemWidget(item, Column::Progress))) {
        if(job->state == State::Processing) {
            bar->setRange(0, 0); // busy: converting / merging
        }
        else {
            bar->setRange(0, 1000);
            const double percent = job->state == State::Done ? 100.0 : job->percent;
            bar->setValue(static_cast<int>(percent * 10.0));
            bar->setFormat(u"%1%"_s.arg(percent, 0, 'f', 1));
        }
    }

    const bool running = job->state == State::Running;
    item->setText(Column::Speed, running ? job->speed : QString{});
    item->setText(Column::TimeLeft, running ? job->eta : QString{});

    QString status;
    switch(job->state) {
        case State::Queued:
            status = tr("Waiting");
            break;
        case State::Running:
            status = tr("Downloading");
            break;
        default:
            status = YouTubeDownloader::stateText(*job);
            break;
    }
    item->setText(Column::Status, status);

    const QString where = QDir::toNativeSeparators(job->filePath.isEmpty() ? job->folder : job->filePath);
    item->setToolTip(Column::Title, job->title + u"\n"_s + where);
    item->setToolTip(Column::Status, YouTubeDownloader::stateText(*job) + u"\n"_s + where);
}

void YouTubeDownloadsWidget::rebuild()
{
    m_list->clear();
    if(m_downloader) {
        for(const auto& job : m_downloader->jobs()) {
            addRow(job.id);
        }
    }
    updateButtons();
}

void YouTubeDownloadsWidget::updateButtons()
{
    bool canPause{false};
    bool canResume{false};
    bool canCancel{false};
    bool canOpen{false};
    bool anyFinished{false};

    using State = YouTubeDownloader::State;
    if(m_downloader) {
        const QList<int> ids = selectedIds();
        for(const int id : ids) {
            if(const auto* job = m_downloader->job(id)) {
                canPause  = canPause || job->state == State::Queued || job->state == State::Running;
                canResume = canResume || job->state == State::Paused;
                canCancel = canCancel || YouTubeDownloader::isActive(job->state);
                canOpen   = canOpen || !job->folder.isEmpty();
            }
        }
        for(const auto& job : m_downloader->jobs()) {
            anyFinished = anyFinished || !YouTubeDownloader::isActive(job.state);
        }
    }

    m_pause->setEnabled(canPause);
    m_resume->setEnabled(canResume);
    m_cancel->setEnabled(canCancel);
    m_open->setEnabled(canOpen);
    m_clear->setEnabled(anyFinished);
}

void YouTubeDownloadsWidget::showMenu(const QPoint& pos)
{
    if(QTreeWidgetItem* item = m_list->itemAt(pos); item && !item->isSelected()) {
        m_list->clearSelection();
        item->setSelected(true);
    }
    updateButtons();

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->addAction(tr("&Pause"), this, &YouTubeDownloadsWidget::pauseSelected)->setEnabled(m_pause->isEnabled());
    menu->addAction(tr("&Resume"), this, &YouTubeDownloadsWidget::resumeSelected)->setEnabled(m_resume->isEnabled());
    menu->addAction(tr("&Cancel"), this, &YouTubeDownloadsWidget::cancelSelected)->setEnabled(m_cancel->isEnabled());
    menu->addSeparator();
    menu->addAction(tr("&Open folder"), this, [this]() {
            if(const auto ids = selectedIds(); !ids.isEmpty()) {
                openFolder(ids.constFirst());
            }
        })->setEnabled(m_open->isEnabled());
    menu->addAction(tr("Clear &finished"), this, [this]() {
            if(m_downloader) {
                m_downloader->clearFinished();
            }
        })->setEnabled(m_clear->isEnabled());
    menu->popup(m_list->viewport()->mapToGlobal(pos));
}

void YouTubeDownloadsWidget::pauseSelected()
{
    if(m_downloader) {
        for(const int id : selectedIds()) {
            m_downloader->pause(id);
        }
    }
    updateButtons();
}

void YouTubeDownloadsWidget::resumeSelected()
{
    if(m_downloader) {
        for(const int id : selectedIds()) {
            m_downloader->resume(id);
        }
    }
    updateButtons();
}

void YouTubeDownloadsWidget::cancelSelected()
{
    if(m_downloader) {
        for(const int id : selectedIds()) {
            m_downloader->cancel(id);
        }
    }
    updateButtons();
}

void YouTubeDownloadsWidget::openFolder(int id)
{
    if(!m_downloader) {
        return;
    }
    const auto* job = m_downloader->job(id);
    if(!job) {
        return;
    }
    QString path = job->folder;
    if(!job->filePath.isEmpty() && QFileInfo::exists(job->filePath)) {
        path = QFileInfo{job->filePath}.absolutePath();
    }
    QDir{}.mkpath(path);
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
} // namespace Fooyin::YouTube

#include "moc_youtubedownloadswidget.cpp"
