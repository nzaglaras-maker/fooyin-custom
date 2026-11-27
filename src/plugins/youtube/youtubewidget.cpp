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

#include "youtubewidget.h"

#include <gui/playlist/playlistinteractor.h>
#include <gui/trackselectioncontroller.h>
#include <utils/stringutils.h>

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

using namespace Qt::StringLiterals;

namespace {
constexpr int VideoIndexRole = Qt::UserRole + 1;
constexpr int SortRole       = Qt::UserRole + 2;
constexpr int JobIdRole      = Qt::UserRole + 3;

enum Column : uint8_t
{
    Number = 0,
    Title,
    Channel,
    Duration,
    Views,
    Uploaded,
    ColumnCount,
};

enum DownloadColumn : uint8_t
{
    DownloadTitle = 0,
    DownloadType,
    DownloadStatus,
};

QString compactCount(qint64 count)
{
    if(count < 0) {
        return {};
    }
    const auto format = [](double value, const char* suffix) {
        return QString::number(value, 'f', value < 10.0 ? 1 : 0) + QLatin1String{suffix};
    };
    if(count >= 1'000'000'000) {
        return format(static_cast<double>(count) / 1e9, "B");
    }
    if(count >= 1'000'000) {
        return format(static_cast<double>(count) / 1e6, "M");
    }
    if(count >= 1'000) {
        return format(static_cast<double>(count) / 1e3, "K");
    }
    return QString::number(count);
}

//! Sorts numeric columns by value (SortRole) and text columns case-insensitively
class ResultItem : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;

    bool operator<(const QTreeWidgetItem& other) const override
    {
        const int column = treeWidget() ? treeWidget()->sortColumn() : 0;
        const QVariant a = data(column, SortRole);
        const QVariant b = other.data(column, SortRole);
        if(a.isValid() || b.isValid()) {
            // Rows without a value (e.g. live streams, unknown view counts) sort first
            return a.toLongLong() < b.toLongLong();
        }
        return QString::compare(text(column), other.text(column), Qt::CaseInsensitive) < 0;
    }
};

void showInFolder(const QString& path)
{
#ifdef Q_OS_WIN
    if(QFileInfo::exists(path)) {
        QProcess::startDetached(u"explorer.exe"_s, {u"/select,"_s + QDir::toNativeSeparators(path)});
        return;
    }
#endif
    const QFileInfo info{path};
    QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? path : info.absolutePath()));
}
} // namespace

namespace Fooyin::YouTube {
YouTubeWidget::YouTubeWidget(PlaylistInteractor* playlistInteractor, TrackSelectionController* trackSelection,
                             YouTubeDownloader* downloader, QWidget* parent)
    : FyWidget{parent}
    , m_playlistInteractor{playlistInteractor}
    , m_trackSelection{trackSelection}
    , m_downloader{downloader}
    , m_input{new QLineEdit(this)}
    , m_searchButton{new QPushButton(tr("&Search"), this)}
    , m_splitter{new QSplitter(Qt::Vertical, this)}
    , m_results{new QTreeWidget(this)}
    , m_downloads{new QTreeWidget(this)}
    , m_status{new QLabel(this)}
    , m_moreButton{new QPushButton(tr("&More"), this)}
    , m_playButton{new QPushButton(tr("&Play"), this)}
    , m_addButton{new QPushButton(tr("&Add"), this)}
    , m_newPlaylistButton{new QPushButton(tr("&New playlist"), this)}
    , m_downloadButton{new QToolButton(this)}
    , m_watcher{new QFutureWatcher<ListResult>(this)}
{
    setObjectName(u"YouTubeWidget"_s);

    m_input->setObjectName(u"YouTubeSearchInput"_s);
    m_input->setPlaceholderText(tr("Search YouTube or paste a link"));
    m_input->setToolTip(tr("Search YouTube, or paste a video, playlist or channel link"));
    m_input->setClearButtonEnabled(true);
    m_input->setAccessibleName(tr("YouTube search"));
    m_searchButton->setObjectName(u"YouTubeSearchButton"_s);

    m_results->setObjectName(u"YouTubeResults"_s);
    m_results->setAccessibleName(tr("YouTube results"));
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setAlternatingRowColors(true);
    m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_results->setContextMenuPolicy(Qt::CustomContextMenu);
    m_results->setHeaderLabels({u"#"_s, tr("Title"), tr("Channel"), tr("Duration"), tr("Views"), tr("Uploaded")});
    m_results->headerItem()->setToolTip(Column::Number, tr("Original order (relevance)"));
    m_results->setSortingEnabled(true);
    m_results->sortByColumn(Column::Number, Qt::AscendingOrder);

    auto* header = m_results->header();
    header->setStretchLastSection(false);
    header->setSectionsMovable(true);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(Column::Title, QHeaderView::Stretch);
    header->resizeSection(Column::Number, 32);
    header->resizeSection(Column::Channel, 110);
    header->resizeSection(Column::Duration, 60);
    header->resizeSection(Column::Views, 60);
    header->resizeSection(Column::Uploaded, 80);
    // Narrow by default: channel, views and upload date can be turned on from the header's menu
    header->setSectionHidden(Column::Channel, true);
    header->setSectionHidden(Column::Views, true);
    header->setSectionHidden(Column::Uploaded, true);

    m_downloads->setObjectName(u"YouTubeDownloads"_s);
    m_downloads->setAccessibleName(tr("YouTube downloads"));
    m_downloads->setRootIsDecorated(false);
    m_downloads->setUniformRowHeights(true);
    m_downloads->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_downloads->setContextMenuPolicy(Qt::CustomContextMenu);
    m_downloads->setHeaderLabels({tr("Download"), tr("Type"), tr("Status")});
    m_downloads->header()->setStretchLastSection(false);
    m_downloads->header()->setSectionResizeMode(DownloadColumn::DownloadTitle, QHeaderView::Stretch);
    m_downloads->header()->setSectionResizeMode(DownloadColumn::DownloadType, QHeaderView::ResizeToContents);
    m_downloads->header()->setSectionResizeMode(DownloadColumn::DownloadStatus, QHeaderView::Interactive);
    m_downloads->header()->resizeSection(DownloadColumn::DownloadStatus, 120);
    m_downloads->setVisible(false);

    m_splitter->setObjectName(u"YouTubeSplitter"_s);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->addWidget(m_results);
    m_splitter->addWidget(m_downloads);
    m_splitter->setStretchFactor(0, 3);
    m_splitter->setStretchFactor(1, 1);

    m_status->setObjectName(u"YouTubeStatus"_s);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setWordWrap(true);

    m_playButton->setObjectName(u"YouTubePlayButton"_s);
    m_addButton->setObjectName(u"YouTubeAddButton"_s);
    m_newPlaylistButton->setObjectName(u"YouTubeNewPlaylistButton"_s);
    m_moreButton->setObjectName(u"YouTubeMoreButton"_s);
    m_moreButton->setToolTip(tr("Load more search results"));

    auto* downloadMenu = new QMenu(m_downloadButton);
    auto* downloadAudio
        = downloadMenu->addAction(tr("Download &audio"), this, [this]() { downloadSelected(YouTubeDownloader::Kind::Audio); });
    auto* downloadVideo
        = downloadMenu->addAction(tr("Download &video"), this, [this]() { downloadSelected(YouTubeDownloader::Kind::Video); });
    downloadAudio->setObjectName(u"YouTubeDownloadAudio"_s);
    downloadVideo->setObjectName(u"YouTubeDownloadVideo"_s);
    m_downloadButton->setObjectName(u"YouTubeDownloadButton"_s);
    m_downloadButton->setText(tr("&Download"));
    m_downloadButton->setToolTip(tr("Download the selected videos, or just their audio"));
    m_downloadButton->setMenu(downloadMenu);
    m_downloadButton->setPopupMode(QToolButton::InstantPopup);
    m_downloadButton->setToolButtonStyle(Qt::ToolButtonTextOnly);

    auto* searchRow = new QHBoxLayout();
    searchRow->addWidget(m_input, 1);
    searchRow->addWidget(m_searchButton);

    // Two rows of buttons so the widget still fits in a narrow side panel
    auto* playRow = new QHBoxLayout();
    playRow->addWidget(m_playButton);
    playRow->addWidget(m_addButton);
    playRow->addWidget(m_newPlaylistButton);
    playRow->addStretch();

    auto* moreRow = new QHBoxLayout();
    moreRow->addWidget(m_downloadButton);
    moreRow->addStretch();
    moreRow->addWidget(m_moreButton);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(searchRow);
    layout->addWidget(m_splitter, 1);
    layout->addWidget(m_status);
    layout->addLayout(playRow);
    layout->addLayout(moreRow);

    QObject::connect(m_searchButton, &QPushButton::clicked, this, &YouTubeWidget::runInput);
    QObject::connect(m_input, &QLineEdit::returnPressed, this, &YouTubeWidget::runInput);
    QObject::connect(m_moreButton, &QPushButton::clicked, this, [this]() {
        if(m_link.type != LinkType::Search) {
            return;
        }
        Link next  = m_link;
        next.limit = m_link.limit > 0 ? m_link.limit : config().searchResults;
        next.pos   = static_cast<int>(m_videos.size());
        startList(next, true);
    });
    QObject::connect(m_playButton, &QPushButton::clicked, this, &YouTubeWidget::playSelected);
    QObject::connect(m_addButton, &QPushButton::clicked, this, &YouTubeWidget::addToCurrent);
    QObject::connect(m_newPlaylistButton, &QPushButton::clicked, this, &YouTubeWidget::sendToNew);
    QObject::connect(m_results, &QTreeWidget::itemDoubleClicked, this, &YouTubeWidget::playItem);
    QObject::connect(m_results, &QTreeWidget::itemSelectionChanged, this, &YouTubeWidget::updateButtons);
    QObject::connect(m_results, &QWidget::customContextMenuRequested, this, &YouTubeWidget::showResultsMenu);
    QObject::connect(header, &QWidget::customContextMenuRequested, this, &YouTubeWidget::showHeaderMenu);
    QObject::connect(m_downloads, &QWidget::customContextMenuRequested, this, &YouTubeWidget::showDownloadsMenu);
    QObject::connect(m_downloads, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if(!m_downloader || !item) {
            return;
        }
        const auto* job = m_downloader->job(item->data(0, JobIdRole).toInt());
        if(job && job->state == YouTubeDownloader::State::Done && !job->filePath.isEmpty()) {
            showInFolder(job->filePath);
        }
    });
    QObject::connect(m_watcher, &QFutureWatcherBase::finished, this, &YouTubeWidget::listFinished);

    if(m_downloader) {
        QObject::connect(m_downloader, &YouTubeDownloader::jobAdded, this, &YouTubeWidget::addDownloadRow);
        QObject::connect(m_downloader, &YouTubeDownloader::jobChanged, this, &YouTubeWidget::updateDownloadRow);
        QObject::connect(m_downloader, &YouTubeDownloader::jobsCleared, this, &YouTubeWidget::rebuildDownloads);
        QObject::connect(m_downloader, &YouTubeDownloader::downloadFinished, this, &YouTubeWidget::downloadFinished);
        rebuildDownloads();
    }

    m_status->setText(tr("Search YouTube, then double-click a result to play it. Right-click for more."));
    updateButtons();
}

YouTubeWidget::~YouTubeWidget()
{
    m_stop.request_stop();
    m_watcher->waitForFinished();
}

QString YouTubeWidget::name() const
{
    return tr("YouTube");
}

QString YouTubeWidget::layoutName() const
{
    return u"YouTube"_s;
}

void YouTubeWidget::saveLayoutData(QJsonObject& layout)
{
    layout["ResultsHeader"_L1] = QString::fromLatin1(m_results->header()->saveState().toBase64());
    layout["Splitter"_L1]      = QString::fromLatin1(m_splitter->saveState().toBase64());
}

void YouTubeWidget::loadLayoutData(const QJsonObject& layout)
{
    if(const QString header = layout.value("ResultsHeader"_L1).toString(); !header.isEmpty()) {
        m_results->header()->restoreState(QByteArray::fromBase64(header.toLatin1()));
        // Restoring the state also restores the saved sort column; keep sorting enabled
        m_results->setSortingEnabled(true);
    }
    if(const QString splitter = layout.value("Splitter"_L1).toString(); !splitter.isEmpty()) {
        m_splitter->restoreState(QByteArray::fromBase64(splitter.toLatin1()));
    }
}

void YouTubeWidget::setInput(const QString& text)
{
    m_input->setText(text);
}

void YouTubeWidget::focusSearch()
{
    m_input->setFocus(Qt::OtherFocusReason);
    m_input->selectAll();
}

void YouTubeWidget::runInput()
{
    const QString text = m_input->text().trimmed();
    if(text.isEmpty()) {
        return;
    }

    Link link = parseLink(text);
    if(!link.isValid()) {
        link.type  = LinkType::Search;
        link.query = text;
    }
    if(link.type == LinkType::Search && link.limit <= 0) {
        link.limit = config().searchResults;
    }
    if(link.type == LinkType::Search) {
        link.pos = 0;
    }

    startList(link, false);
}

void YouTubeWidget::startList(const Link& link, bool append)
{
    if(m_watcher->isRunning()) {
        m_stop.request_stop();
        m_watcher->waitForFinished();
    }

    m_stop   = {};
    m_link   = link;
    m_append = append;

    m_status->setText(link.type == LinkType::Search ? tr("Searching YouTube for \"%1\"…").arg(link.query)
                                                    : tr("Loading %1…").arg(describeLink(link)));
    m_searchButton->setEnabled(false);
    m_moreButton->setEnabled(false);

    m_watcher->setFuture(QtConcurrent::run([link, token = m_stop.get_token()]() { return listVideos(link, token); }));
}

void YouTubeWidget::listFinished()
{
    m_searchButton->setEnabled(true);

    const ListResult result = m_watcher->result();
    if(!result.error.isEmpty() && result.videos.empty()) {
        m_status->setText(tr("Failed: %1").arg(result.error));
        updateButtons();
        return;
    }

    if(!m_append) {
        m_results->clear();
        m_videos.clear();
        m_listTitle = result.title;
    }

    QList<QTreeWidgetItem*> items;
    for(const VideoInfo& video : result.videos) {
        if(std::ranges::any_of(m_videos, [&video](const VideoInfo& existing) { return existing.id == video.id; })) {
            continue;
        }
        const int index = static_cast<int>(m_videos.size());

        auto* item = new ResultItem();
        item->setText(Column::Number, QString::number(index + 1));
        item->setData(Column::Number, SortRole, index);
        item->setTextAlignment(Column::Number, Qt::AlignRight | Qt::AlignVCenter);

        item->setText(Column::Title, video.title);
        item->setToolTip(Column::Title,
                         video.channel.isEmpty() ? video.title : u"%1\n%2"_s.arg(video.title, video.channel));
        item->setText(Column::Channel, video.channel);
        item->setToolTip(Column::Channel, video.channel);

        item->setText(Column::Duration,
                      video.isLive ? tr("Live") : (video.durationMs > 0 ? Utils::msToString(video.durationMs) : u""_s));
        item->setData(Column::Duration, SortRole, static_cast<qlonglong>(video.isLive ? 0 : video.durationMs));
        item->setTextAlignment(Column::Duration, Qt::AlignRight | Qt::AlignVCenter);

        item->setText(Column::Views, compactCount(video.viewCount));
        item->setData(Column::Views, SortRole, static_cast<qlonglong>(video.viewCount));
        if(video.viewCount >= 0) {
            item->setToolTip(Column::Views, QLocale{}.toString(video.viewCount));
        }
        item->setTextAlignment(Column::Views, Qt::AlignRight | Qt::AlignVCenter);

        if(video.uploadDate.size() == 8) {
            item->setText(Column::Uploaded, u"%1-%2-%3"_s.arg(video.uploadDate.left(4), video.uploadDate.mid(4, 2),
                                                              video.uploadDate.mid(6, 2)));
            item->setData(Column::Uploaded, SortRole, video.uploadDate.toLongLong());
        }
        else {
            item->setData(Column::Uploaded, SortRole, qlonglong{0});
        }

        item->setData(0, VideoIndexRole, index);
        m_videos.push_back(video);
        items.push_back(item);
    }
    m_results->addTopLevelItems(items);

    if(m_videos.empty()) {
        m_status->setText(tr("No results."));
    }
    else if(m_link.type == LinkType::Search) {
        m_status->setText(tr("%n result(s) for \"%1\".", nullptr, static_cast<int>(m_videos.size())).arg(m_link.query));
    }
    else {
        m_status->setText(tr("%1: %n video(s).", nullptr, static_cast<int>(m_videos.size()))
                              .arg(m_listTitle.isEmpty() ? describeLink(m_link) : m_listTitle));
    }

    updateButtons();
}

void YouTubeWidget::updateButtons()
{
    const bool hasResults = !m_videos.empty();
    const bool selected   = !m_results->selectedItems().isEmpty();

    m_moreButton->setVisible(m_link.type == LinkType::Search);
    m_moreButton->setEnabled(hasResults && !m_watcher->isRunning());
    m_playButton->setEnabled(hasResults);
    m_addButton->setEnabled(hasResults);
    m_newPlaylistButton->setEnabled(hasResults);
    m_downloadButton->setEnabled(selected);

    m_addButton->setToolTip(selected ? tr("Add the selected videos to the current playlist")
                                     : tr("Add all results to the current playlist"));
    m_newPlaylistButton->setToolTip(selected ? tr("Send the selected videos to a new playlist")
                                             : tr("Send all results to a new playlist"));
    m_downloadButton->setToolTip(selected ? tr("Download the selected videos, or just their audio")
                                          : tr("Select one or more results to download"));
}

QList<QTreeWidgetItem*> YouTubeWidget::rowsInViewOrder(bool selectedOnly) const
{
    QList<QTreeWidgetItem*> items;
    if(selectedOnly) {
        items = m_results->selectedItems();
        std::ranges::sort(items, [this](QTreeWidgetItem* a, QTreeWidgetItem* b) {
            return m_results->indexOfTopLevelItem(a) < m_results->indexOfTopLevelItem(b);
        });
    }
    else {
        for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
            items.push_back(m_results->topLevelItem(i));
        }
    }
    return items;
}

std::vector<VideoInfo> YouTubeWidget::videosForRows(const QList<QTreeWidgetItem*>& rows) const
{
    std::vector<VideoInfo> videos;
    for(const QTreeWidgetItem* item : rows) {
        const int index = item->data(0, VideoIndexRole).toInt();
        if(index >= 0 && std::cmp_less(index, m_videos.size())) {
            videos.push_back(m_videos.at(index));
        }
    }
    return videos;
}

TrackList YouTubeWidget::tracksForRows(bool selectedOnly) const
{
    QList<QTreeWidgetItem*> rows = rowsInViewOrder(selectedOnly);
    if(rows.isEmpty() && selectedOnly) {
        rows = rowsInViewOrder(false);
    }

    TrackList tracks;
    for(const VideoInfo& video : videosForRows(rows)) {
        tracks.push_back(trackForVideo(video));
    }
    return tracks;
}

void YouTubeWidget::playSelected()
{
    const auto selected = m_results->selectedItems();
    if(selected.size() == 1) {
        playItem(selected.constFirst());
        return;
    }
    const TrackList tracks = tracksForRows(true);
    if(!tracks.empty()) {
        m_trackSelection->startPlayback(tracks, 0);
    }
}

void YouTubeWidget::playItem(QTreeWidgetItem* item)
{
    if(!item) {
        return;
    }
    // Play the whole result list (in the order shown) starting at the chosen video, like a playlist
    const TrackList tracks = tracksForRows(false);
    m_trackSelection->startPlayback(tracks, m_results->indexOfTopLevelItem(item));
}

void YouTubeWidget::addToCurrent()
{
    const TrackList tracks = tracksForRows(true);
    m_playlistInteractor->tracksToCurrentPlaylist(tracks);
    m_status->setText(tr("Added %n track(s) to the current playlist.", nullptr, static_cast<int>(tracks.size())));
}

void YouTubeWidget::sendToNew()
{
    const TrackList tracks = tracksForRows(true);
    QString name           = m_listTitle.trimmed();
    if(name.isEmpty()) {
        name = tr("YouTube");
    }
    m_playlistInteractor->tracksToNewPlaylist(name, tracks, false);
    m_status->setText(tr("Sent %n track(s) to playlist \"%1\".", nullptr, static_cast<int>(tracks.size())).arg(name));
}

void YouTubeWidget::downloadSelected(YouTubeDownloader::Kind kind)
{
    if(!m_downloader) {
        return;
    }
    const std::vector<VideoInfo> videos = videosForRows(rowsInViewOrder(true));
    if(videos.empty()) {
        m_status->setText(tr("Select the videos to download first."));
        return;
    }

    const int queued     = m_downloader->download(videos, kind);
    const Config cfg     = config();
    const QString folder = QDir::toNativeSeparators(kind == YouTubeDownloader::Kind::Audio ? audioDownloadDir(cfg)
                                                                                           : videoDownloadDir(cfg));
    if(queued == 0) {
        m_status->setText(tr("Already downloading."));
        return;
    }
    m_status->setText(kind == YouTubeDownloader::Kind::Audio
                          ? tr("Downloading audio of %n video(s) to %1", nullptr, queued).arg(folder)
                          : tr("Downloading %n video(s) to %1", nullptr, queued).arg(folder));
}

void YouTubeWidget::showResultsMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = m_results->itemAt(pos);
    if(!item) {
        return;
    }
    if(!item->isSelected()) {
        m_results->setCurrentItem(item);
    }

    const std::vector<VideoInfo> videos = videosForRows(rowsInViewOrder(true));
    if(videos.empty()) {
        return;
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    menu->addAction(tr("&Play"), this, &YouTubeWidget::playSelected);
    menu->addAction(tr("&Add to current playlist"), this, &YouTubeWidget::addToCurrent);
    menu->addAction(tr("Send to &new playlist"), this, &YouTubeWidget::sendToNew);
    menu->addSeparator();
    menu->addAction(tr("Download &audio"), this, [this]() { downloadSelected(YouTubeDownloader::Kind::Audio); });
    menu->addAction(tr("Download &video"), this, [this]() { downloadSelected(YouTubeDownloader::Kind::Video); });
    menu->addSeparator();
    menu->addAction(tr("&Copy link"), this, [videos]() {
        QStringList links;
        for(const VideoInfo& video : videos) {
            links.push_back(video.webpageUrl.isEmpty() ? watchUrl(video.id) : video.webpageUrl);
        }
        QApplication::clipboard()->setText(links.join(u'\n'));
    });
    if(videos.size() == 1) {
        const VideoInfo video = videos.front();
        menu->addAction(tr("Open in &browser"), this, [video]() {
            QDesktopServices::openUrl(QUrl{video.webpageUrl.isEmpty() ? watchUrl(video.id) : video.webpageUrl});
        });
        if(!video.channel.isEmpty()) {
            menu->addAction(tr("Search this c&hannel's name"), this, [this, video]() {
                m_input->setText(video.channel);
                runInput();
            });
        }
    }

    menu->popup(m_results->viewport()->mapToGlobal(pos));
}

void YouTubeWidget::showHeaderMenu(const QPoint& pos)
{
    auto* header = m_results->header();
    auto* menu   = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    auto* sortMenu = menu->addMenu(tr("&Sort by"));
    for(int column{0}; column < Column::ColumnCount; ++column) {
        const QString title = column == Column::Number ? tr("Relevance (original order)")
                                                       : m_results->headerItem()->text(column);
        sortMenu->addAction(title, this, [this, column]() {
            // Numbers and dates read best largest/newest first; text A-Z; relevance as returned
            const bool descending = column == Column::Views || column == Column::Uploaded;
            m_results->sortByColumn(column, descending ? Qt::DescendingOrder : Qt::AscendingOrder);
        });
    }

    auto* columnsMenu = menu->addMenu(tr("&Columns"));
    for(int column{0}; column < Column::ColumnCount; ++column) {
        if(column == Column::Title) {
            continue;
        }
        auto* action = columnsMenu->addAction(m_results->headerItem()->text(column));
        action->setCheckable(true);
        action->setChecked(!header->isSectionHidden(column));
        QObject::connect(action, &QAction::toggled, this,
                         [header, column](bool checked) { header->setSectionHidden(column, !checked); });
    }

    menu->popup(header->mapToGlobal(pos));
}

void YouTubeWidget::showDownloadsMenu(const QPoint& pos)
{
    if(!m_downloader) {
        return;
    }

    QList<int> ids;
    for(const QTreeWidgetItem* item : m_downloads->selectedItems()) {
        ids.push_back(item->data(0, JobIdRole).toInt());
    }
    if(QTreeWidgetItem* item = m_downloads->itemAt(pos); item && !item->isSelected()) {
        m_downloads->clearSelection();
        item->setSelected(true);
        ids = {item->data(0, JobIdRole).toInt()};
    }

    QList<QUrl> doneAudio;
    QString firstDoneFile;
    bool anyActive{false};
    for(const int id : std::as_const(ids)) {
        const auto* job = m_downloader->job(id);
        if(!job) {
            continue;
        }
        anyActive = anyActive || YouTubeDownloader::isActive(job->state);
        if(job->state == YouTubeDownloader::State::Done && !job->filePath.isEmpty()) {
            if(firstDoneFile.isEmpty()) {
                firstDoneFile = job->filePath;
            }
            if(job->kind == YouTubeDownloader::Kind::Audio) {
                doneAudio.push_back(QUrl::fromLocalFile(job->filePath));
            }
        }
    }

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(!doneAudio.isEmpty()) {
        menu->addAction(tr("&Add to current playlist"), this,
                        [this, doneAudio]() { m_playlistInteractor->filesToCurrentPlaylist(doneAudio); });
    }
    if(!firstDoneFile.isEmpty()) {
        menu->addAction(tr("&Open"), this,
                        [firstDoneFile]() { QDesktopServices::openUrl(QUrl::fromLocalFile(firstDoneFile)); });
        menu->addAction(tr("Show in &folder"), this, [firstDoneFile]() { showInFolder(firstDoneFile); });
    }
    if(anyActive) {
        menu->addAction(tr("&Cancel"), this, [this, ids]() {
            for(const int id : ids) {
                m_downloader->cancel(id);
            }
        });
    }
    if(!menu->isEmpty()) {
        menu->addSeparator();
    }
    const Config cfg = config();
    menu->addAction(tr("Open a&udio download folder"), this, [cfg]() {
        const QString dir = audioDownloadDir(cfg);
        QDir{}.mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    menu->addAction(tr("Open v&ideo download folder"), this, [cfg]() {
        const QString dir = videoDownloadDir(cfg);
        QDir{}.mkpath(dir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    menu->addAction(tr("C&lear finished"), this, [this]() { m_downloader->clearFinished(); });

    menu->popup(m_downloads->viewport()->mapToGlobal(pos));
}

QTreeWidgetItem* YouTubeWidget::downloadRow(int id) const
{
    for(int i{0}; i < m_downloads->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_downloads->topLevelItem(i);
        if(item->data(0, JobIdRole).toInt() == id) {
            return item;
        }
    }
    return nullptr;
}

void YouTubeWidget::addDownloadRow(int id)
{
    if(!m_downloader || downloadRow(id)) {
        return;
    }
    const auto* job = m_downloader->job(id);
    if(!job) {
        return;
    }

    auto* item = new QTreeWidgetItem(m_downloads);
    item->setData(0, JobIdRole, id);
    item->setText(DownloadColumn::DownloadTitle, job->title);
    item->setToolTip(DownloadColumn::DownloadTitle, job->title);
    item->setText(DownloadColumn::DownloadType,
                  job->kind == YouTubeDownloader::Kind::Audio ? tr("Audio") : tr("Video"));
    updateDownloadRow(id);

    if(!m_downloads->isVisible()) {
        m_downloads->setVisible(true);
        const int total = m_splitter->height();
        if(total > 0) {
            m_splitter->setSizes({total * 2 / 3, total / 3});
        }
    }
}

void YouTubeWidget::updateDownloadRow(int id)
{
    if(!m_downloader) {
        return;
    }
    const auto* job       = m_downloader->job(id);
    QTreeWidgetItem* item = downloadRow(id);
    if(!job || !item) {
        return;
    }

    const QString status = YouTubeDownloader::stateText(*job);
    item->setText(DownloadColumn::DownloadStatus, status);
    QString tip = status;
    if(!job->filePath.isEmpty()) {
        tip += u"\n"_s + QDir::toNativeSeparators(job->filePath);
    }
    else {
        tip += u"\n"_s + QDir::toNativeSeparators(job->folder);
    }
    item->setToolTip(DownloadColumn::DownloadStatus, tip);
    item->setToolTip(DownloadColumn::DownloadTitle, job->title + u"\n"_s + tip);
}

void YouTubeWidget::rebuildDownloads()
{
    m_downloads->clear();
    if(!m_downloader) {
        return;
    }
    for(const auto& job : m_downloader->jobs()) {
        addDownloadRow(job.id);
    }
    if(m_downloader->jobs().empty()) {
        m_downloads->setVisible(false);
    }
}

void YouTubeWidget::downloadFinished(int id)
{
    if(!m_downloader) {
        return;
    }
    if(const auto* job = m_downloader->job(id)) {
        m_status->setText(tr("Saved %1").arg(QDir::toNativeSeparators(job->filePath)));
    }
}
} // namespace Fooyin::YouTube

#include "moc_youtubewidget.cpp"
