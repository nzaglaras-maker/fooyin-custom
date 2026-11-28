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
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSplitter>
#include <QStyle>
#include <QActionGroup>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <QFutureWatcher>

#include <algorithm>
#include <iterator>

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
    Likes,
    AgeLimit,
    Artist,
    Album,
    Category,
    Audio,
    ColumnCount,
};

//! Bump when the result columns or their defaults change, so an older saved header isn't restored
constexpr int ResultsHeaderVersion = 2;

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
#elif defined(Q_OS_MACOS)
    if(QFileInfo::exists(path)) {
        QProcess::startDetached(u"open"_s, {u"-R"_s, path});
        return;
    }
#endif
    const QFileInfo info{path};
    QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? path : info.absolutePath()));
}
} // namespace

namespace {
//! Searches, channels and playlists load a page at a time; "More" loads the next page
bool isPaged(const Fooyin::YouTube::Link& link)
{
    using Fooyin::YouTube::LinkType;
    return link.type == LinkType::Search || link.type == LinkType::Channel || link.type == LinkType::Playlist
        || link.type == LinkType::Feed;
}
} // namespace

namespace Fooyin::YouTube {
YouTubeWidget::YouTubeWidget(PlaylistInteractor* playlistInteractor, TrackSelectionController* trackSelection,
                             YouTubeDownloader* downloader, QWidget* parent)
    : FyWidget{parent}
    , m_playlistInteractor{playlistInteractor}
    , m_trackSelection{trackSelection}
    , m_downloader{downloader}
    , m_backButton{new QToolButton(this)}
    , m_input{new QLineEdit(this)}
    , m_searchButton{new QPushButton(tr("&Search"), this)}
    , m_typeBox{new QComboBox(this)}
    , m_filterButton{new QToolButton(this)}
    , m_filterEdit{new QLineEdit(this)}
    , m_splitter{new QSplitter(Qt::Vertical, this)}
    , m_results{new QTreeWidget(this)}
    , m_downloads{new QTreeWidget(this)}
    , m_status{new QLabel(this)}
    , m_moreButton{new QPushButton(tr("&More"), this)}
    , m_playButton{new QPushButton(tr("&Play"), this)}
    , m_addButton{new QPushButton(tr("&Add"), this)}
    , m_newPlaylistButton{new QPushButton(tr("&New playlist"), this)}
    , m_downloadButton{new QToolButton(this)}
    , m_countBox{new QComboBox(this)}
    , m_watcher{new QFutureWatcher<ListResult>(this)}
{
    setObjectName(u"YouTubeWidget"_s);

    m_input->setObjectName(u"YouTubeSearchInput"_s);
    m_input->setPlaceholderText(tr("Search YouTube or paste a link"));
    m_input->setToolTip(tr("Search YouTube, or paste a video, playlist or channel link"));
    m_input->setClearButtonEnabled(true);
    m_input->setAccessibleName(tr("YouTube search"));
    m_searchButton->setObjectName(u"YouTubeSearchButton"_s);

    m_backButton->setObjectName(u"YouTubeBackButton"_s);
    m_backButton->setText(tr("Back"));
    m_backButton->setArrowType(Qt::LeftArrow);
    m_backButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_backButton->setToolTip(tr("Back to the previous results"));
    m_backButton->setAccessibleName(tr("Back"));
    m_backButton->setVisible(false);

    m_typeBox->setObjectName(u"YouTubeSearchType"_s);
    m_typeBox->setAccessibleName(tr("Search for"));
    m_typeBox->setToolTip(tr("What to search for: YouTube videos, playlists or channels, or songs, albums, artists or "
                             "playlists on YouTube Music"));
    m_typeBox->addItem(tr("Videos"), static_cast<int>(SearchType::Videos));
    m_typeBox->addItem(tr("Playlists"), static_cast<int>(SearchType::Playlists));
    m_typeBox->addItem(tr("Channels"), static_cast<int>(SearchType::Channels));
    m_typeBox->insertSeparator(m_typeBox->count());
    m_typeBox->addItem(tr("Music: songs"), static_cast<int>(SearchType::Songs));
    m_typeBox->addItem(tr("Music: albums"), static_cast<int>(SearchType::Albums));
    m_typeBox->addItem(tr("Music: artists"), static_cast<int>(SearchType::Artists));
    m_typeBox->addItem(tr("Music: playlists"), static_cast<int>(SearchType::MusicPlaylists));
    m_typeBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);

    m_filterEdit->setObjectName(u"YouTubeFilterInput"_s);
    m_filterEdit->setPlaceholderText(tr("Filter results"));
    m_filterEdit->setToolTip(tr("Only show results whose title, channel, artist, album or category contain these words"));
    m_filterEdit->setClearButtonEnabled(true);
    m_filterEdit->setAccessibleName(tr("Filter results"));

    auto* filterMenu = new QMenu(m_filterButton);
    m_filterButton->setObjectName(u"YouTubeFiltersButton"_s);
    m_filterButton->setMenu(filterMenu);
    m_filterButton->setPopupMode(QToolButton::InstantPopup);
    m_filterButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    QObject::connect(filterMenu, &QMenu::aboutToShow, this, &YouTubeWidget::rebuildFilterMenu);
    updateFilterButton();

    m_detailsPool.setMaxThreadCount(3);

    m_results->setObjectName(u"YouTubeResults"_s);
    m_results->setAccessibleName(tr("YouTube results"));
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setAlternatingRowColors(true);
    m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_results->setContextMenuPolicy(Qt::CustomContextMenu);
    m_results->setHeaderLabels({u"#"_s, tr("Title"), tr("Channel"), tr("Duration"), tr("Views"), tr("Uploaded"),
                                tr("Likes"), tr("Age limit"), tr("Artist"), tr("Album"), tr("Category"), tr("Audio")});
    m_results->headerItem()->setToolTip(Column::Number, tr("Original order (relevance)"));
    m_results->setSortingEnabled(true);
    m_results->sortByColumn(Column::Number, Qt::AscendingOrder);

    auto* header = m_results->header();
    header->setStretchLastSection(false);
    header->setSectionsMovable(true);
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    header->setSectionResizeMode(QHeaderView::Interactive);
    // Not stretched: in a narrow side panel a stretched title pushes every other column out of view
    header->resizeSection(Column::Title, 230);
    header->resizeSection(Column::Number, 32);
    header->resizeSection(Column::Channel, 110);
    header->resizeSection(Column::Duration, 60);
    header->resizeSection(Column::Views, 60);
    header->resizeSection(Column::Uploaded, 80);
    header->resizeSection(Column::Likes, 60);
    header->resizeSection(Column::AgeLimit, 60);
    header->resizeSection(Column::Artist, 110);
    header->resizeSection(Column::Album, 110);
    header->resizeSection(Column::Category, 90);
    header->resizeSection(Column::Audio, 100);
    // The rest can be turned on from the header's right-click menu
    for(const int column : {Column::AgeLimit, Column::Artist, Column::Album, Column::Category, Column::Audio}) {
        header->setSectionHidden(column, true);
    }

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
    m_moreButton->setToolTip(tr("Load more results (as many as chosen next to this button)"));

    auto* downloadMenu = new QMenu(m_downloadButton);
    addDownloadActions(downloadMenu);
    // Rebuilt each time, so the "settings format" entry follows the settings
    QObject::connect(downloadMenu, &QMenu::aboutToShow, this, [this, downloadMenu]() {
        downloadMenu->clear();
        addDownloadActions(downloadMenu);
    });
    m_downloadButton->setObjectName(u"YouTubeDownloadButton"_s);
    m_downloadButton->setText(tr("&Download"));
    m_downloadButton->setToolTip(tr("Download the selected videos, or their audio as MP3 or WAV"));
    m_downloadButton->setMenu(downloadMenu);
    m_downloadButton->setPopupMode(QToolButton::InstantPopup);
    m_downloadButton->setToolButtonStyle(Qt::ToolButtonTextOnly);

    // Personal feeds (need the YouTube login from Settings > Playback > YouTube)
    auto* feedsButton = new QToolButton(this);
    feedsButton->setObjectName(u"YouTubeFeedsButton"_s);
    feedsButton->setText(tr("Feeds"));
    feedsButton->setToolTip(tr("Your YouTube home page, subscriptions, history and liked videos (uses your YouTube "
                               "login)"));
    feedsButton->setPopupMode(QToolButton::InstantPopup);
    feedsButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    auto* feedsMenu = new QMenu(feedsButton);
    const auto addFeed = [this, feedsMenu](const QString& text, const Link& link) {
        QObject::connect(feedsMenu->addAction(text), &QAction::triggered, this, [this, link, text]() {
            m_input->clear();
            openLink(link, text);
        });
    };
    addFeed(tr("Home"), {.type = LinkType::Feed, .id = u":ytrec"_s});
    addFeed(tr("Subscriptions"), {.type = LinkType::Feed, .id = u":ytsubs"_s});
    addFeed(tr("History"), {.type = LinkType::Feed, .id = u":ythis"_s});
    addFeed(tr("Liked videos"), {.type = LinkType::Playlist, .id = u"LL"_s});
    feedsButton->setMenu(feedsMenu);

    auto* searchRow = new QHBoxLayout();
    searchRow->addWidget(m_backButton);
    searchRow->addWidget(feedsButton);
    searchRow->addWidget(m_input, 1);
    searchRow->addWidget(m_searchButton);

    auto* filterRow = new QHBoxLayout();
    filterRow->addWidget(m_typeBox);
    filterRow->addWidget(m_filterButton);
    filterRow->addWidget(m_filterEdit, 1);

    // Two rows of buttons so the widget still fits in a narrow side panel
    auto* playRow = new QHBoxLayout();
    playRow->addWidget(m_playButton);
    playRow->addWidget(m_addButton);
    playRow->addWidget(m_newPlaylistButton);
    playRow->addStretch();

    m_countBox->setObjectName(u"YouTubeResultCount"_s);
    m_countBox->setAccessibleName(tr("Results per search"));
    m_countBox->setToolTip(tr("How many results a search loads, and how many more \"More\" adds"));
    for(const int count : {20, 50, 100, 200, 500, 1000}) {
        m_countBox->addItem(tr("%1 results").arg(count), count);
    }
    setResultCount(config().searchResults);

    auto* moreRow = new QHBoxLayout();
    moreRow->addWidget(m_downloadButton);
    moreRow->addStretch();
    moreRow->addWidget(m_countBox);
    moreRow->addWidget(m_moreButton);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addLayout(searchRow);
    layout->addLayout(filterRow);
    layout->addWidget(m_splitter, 1);
    layout->addWidget(m_status);
    layout->addLayout(playRow);
    layout->addLayout(moreRow);

    QObject::connect(m_searchButton, &QPushButton::clicked, this, &YouTubeWidget::runInput);
    QObject::connect(m_backButton, &QToolButton::clicked, this, &YouTubeWidget::goBack);
    QObject::connect(m_typeBox, &QComboBox::activated, this, &YouTubeWidget::searchTypeChanged);
    QObject::connect(m_input, &QLineEdit::returnPressed, this, &YouTubeWidget::runInput);
    QObject::connect(m_filterEdit, &QLineEdit::textChanged, this, [this]() {
        applyLocalFilter();
        updateStatus();
        updateButtons();
    });
    QObject::connect(m_moreButton, &QPushButton::clicked, this, [this]() {
        if(!isPaged(m_link)) {
            return;
        }
        Link next  = m_link;
        next.limit = resultCount();
        if(m_link.type == LinkType::Search && isMusicSearch(m_link.searchType)) {
            if(m_continuation.isEmpty()) {
                return;
            }
            next.continuation = m_continuation;
        }
        else {
            next.pos = static_cast<int>(m_videos.size());
        }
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

    m_status->setText(tr("Search YouTube, then double-click a result to play it (or to open a playlist, album, "
                         "channel or artist). Right-click for more."));
    updateButtons();
}

YouTubeWidget::~YouTubeWidget()
{
    m_stop.request_stop();
    m_detailsStop.request_stop();
    m_actionStop.request_stop();
    m_watcher->waitForFinished();
    m_detailsPool.waitForDone(5000);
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
    layout["ResultsHeader"_L1]  = QString::fromLatin1(m_results->header()->saveState().toBase64());
    layout["ResultsColumns"_L1] = ResultsHeaderVersion;
    layout["Splitter"_L1]       = QString::fromLatin1(m_splitter->saveState().toBase64());
    layout["SearchType"_L1]     = static_cast<int>(searchType());
    layout["ResultCount"_L1]    = resultCount();
}

void YouTubeWidget::loadLayoutData(const QJsonObject& layout)
{
    // A header saved with a different set of columns would hide or sort the wrong ones; keep the defaults then
    const bool sameColumns = layout.value("ResultsColumns"_L1).toInt() == ResultsHeaderVersion;
    if(const QString header = layout.value("ResultsHeader"_L1).toString(); sameColumns && !header.isEmpty()) {
        m_results->header()->restoreState(QByteArray::fromBase64(header.toLatin1()));
        // Restoring the state also restores the saved sort column; keep sorting enabled
        m_results->setSortingEnabled(true);
    }
    if(const QString splitter = layout.value("Splitter"_L1).toString(); !splitter.isEmpty()) {
        m_splitter->restoreState(QByteArray::fromBase64(splitter.toLatin1()));
    }
    if(const int count = layout.value("ResultCount"_L1).toInt(); count > 0) {
        setResultCount(count);
    }
    if(const int index = m_typeBox->findData(layout.value("SearchType"_L1).toInt()); index >= 0) {
        m_typeBox->setCurrentIndex(index);
        updateFilterButton();
        m_input->setPlaceholderText(isMusicSearch(searchType()) ? tr("Search YouTube Music or paste a link")
                                                                : tr("Search YouTube or paste a link"));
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
        link.limit = resultCount();
    }
    if(link.type == LinkType::Search) {
        link.pos        = 0;
        link.filters    = m_filters;
        link.searchType = searchType();
    }

    // A new search starts over: Back no longer leads anywhere
    m_history.clear();
    m_opening = false;
    startList(link, false);
}

int YouTubeWidget::resultCount() const
{
    return std::max(m_countBox->currentData().toInt(), 1);
}

void YouTubeWidget::setResultCount(int count)
{
    int index = m_countBox->findData(count);
    if(index < 0) {
        // A count from the settings that isn't one of the choices: add it in order
        index = 0;
        while(index < m_countBox->count() && m_countBox->itemData(index).toInt() < count) {
            ++index;
        }
        m_countBox->insertItem(index, tr("%1 results").arg(count), count);
    }
    m_countBox->setCurrentIndex(index);
}

SearchType YouTubeWidget::searchType() const
{
    return static_cast<SearchType>(m_typeBox->currentData().toInt());
}

void YouTubeWidget::searchTypeChanged()
{
    updateFilterButton();
    m_input->setPlaceholderText(isMusicSearch(searchType()) ? tr("Search YouTube Music or paste a link")
                                                            : tr("Search YouTube or paste a link"));
    rerunSearch();
}

void YouTubeWidget::rerunSearch()
{
    const QString text = m_input->text().trimmed();
    if(!text.isEmpty()) {
        const Link link = parseLink(text);
        if(!link.isValid() || link.type == LinkType::Search) {
            runInput();
        }
    }
}

void YouTubeWidget::openLink(const Link& linkToOpen, const QString& title)
{
    if(!linkToOpen.isValid()) {
        return;
    }
    Link link = linkToOpen;
    if((link.type == LinkType::Channel || link.type == LinkType::Playlist || link.type == LinkType::Feed)
       && link.limit <= 0) {
        // Load channels and playlists a page at a time, like searches ("More" loads the next page)
        link.limit = resultCount();
        link.pos   = 0;
    }
    if(!m_opening) {
        m_history.push_back({.link         = m_link,
                             .title        = m_listTitle,
                             .continuation = m_continuation,
                             .videos       = m_videos,
                             .input        = m_input->text()});
    }
    m_opening = true;
    startList(link, false, title.isEmpty() ? QString{} : u"\u201c%1\u201d"_s.arg(title));
}

void YouTubeWidget::goBack()
{
    if(m_history.empty() || m_watcher->isRunning()) {
        return;
    }

    Page page = std::move(m_history.back());
    m_history.pop_back();

    m_detailsStop.request_stop();
    m_detailsStop = {};

    m_link          = page.link;
    m_listTitle     = page.title;
    m_continuation  = page.continuation;
    m_moreAvailable = true;
    m_input->setText(page.input);
    m_results->clear();
    m_videos.clear();
    addRows(page.videos);
}

void YouTubeWidget::loadItemTracks(const VideoInfo& item, std::function<void(const TrackList&, const QString&)> done)
{
    m_status->setText(tr("Loading \u201c%1\u201d…").arg(item.title));

    auto* watcher = new QFutureWatcher<ListResult>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this,
                     [this, watcher, done = std::move(done), title = item.title]() {
                         watcher->deleteLater();
                         const ListResult result = watcher->result();
                         TrackList tracks;
                         for(const VideoInfo& video : result.videos) {
                             if(video.kind == ItemKind::Video) {
                                 tracks.push_back(trackForVideo(video));
                             }
                         }
                         if(tracks.empty()) {
                             m_status->setText(result.error.isEmpty()
                                                   ? tr("\u201c%1\u201d has no videos.").arg(title)
                                                   : tr("Failed: %1").arg(result.error));
                             return;
                         }
                         done(tracks, title);
                     });
    watcher->setFuture(QtConcurrent::run(
        [link = linkForItem(item), token = m_actionStop.get_token()]() { return listVideos(link, token); }));
}

const VideoInfo* YouTubeWidget::itemInfo(const QTreeWidgetItem* item) const
{
    if(!item) {
        return nullptr;
    }
    const int index = item->data(0, VideoIndexRole).toInt();
    if(index < 0 || std::cmp_greater_equal(index, m_videos.size())) {
        return nullptr;
    }
    return &m_videos.at(index);
}

std::optional<VideoInfo> YouTubeWidget::selectedContainer() const
{
    const std::vector<VideoInfo> items = videosForRows(rowsInViewOrder(true), false);
    if(items.size() == 1 && items.front().kind != ItemKind::Video) {
        return items.front();
    }
    return {};
}

void YouTubeWidget::startList(const Link& link, bool append, const QString& what)
{
    if(m_watcher->isRunning()) {
        m_stop.request_stop();
        m_watcher->waitForFinished();
    }

    m_stop   = {};
    m_link   = link;
    m_append = append;
    if(!append) {
        // Details still loading for the previous results are no longer wanted
        m_detailsStop.request_stop();
        m_detailsStop = {};
    }

    if(link.type == LinkType::Search) {
        m_status->setText(isMusicSearch(link.searchType) ? tr("Searching YouTube Music for \"%1\"…").arg(link.query)
                                                         : tr("Searching YouTube for \"%1\"…").arg(link.query));
    }
    else {
        m_status->setText(tr("Loading %1…").arg(what.isEmpty() ? describeLink(link) : what));
    }
    m_searchButton->setEnabled(false);
    m_moreButton->setEnabled(false);
    m_backButton->setEnabled(false);

    m_watcher->setFuture(QtConcurrent::run([link, token = m_stop.get_token()]() { return listVideos(link, token); }));
}

void YouTubeWidget::listFinished()
{
    m_searchButton->setEnabled(true);

    const ListResult result = m_watcher->result();
    const bool opening      = std::exchange(m_opening, false);
    if(!result.error.isEmpty() && result.videos.empty()) {
        if(opening && !m_history.empty()) {
            // The results shown are still those of the previous page
            m_link         = m_history.back().link;
            m_continuation = m_history.back().continuation;
            m_history.pop_back();
        }
        m_status->setText(tr("Failed: %1").arg(result.error));
        updateButtons();
        return;
    }

    if(!m_append) {
        m_results->clear();
        m_videos.clear();
        m_listTitle = result.title;
    }
    m_continuation = result.continuation;
    // A channel or playlist page that came back short was the last one
    m_moreAvailable = m_link.type == LinkType::Search || m_link.limit <= 0
                   || std::cmp_greater_equal(result.videos.size(), m_link.limit);
    addRows(result.videos);
}

void YouTubeWidget::addRows(const std::vector<VideoInfo>& videos)
{
    QList<QTreeWidgetItem*> items;
    std::vector<VideoInfo> added;
    for(const VideoInfo& video : videos) {
        if(std::ranges::any_of(m_videos, [&video](const VideoInfo& existing) { return existing.id == video.id; })) {
            continue;
        }
        const int index = static_cast<int>(m_videos.size());

        auto* item = new ResultItem();
        item->setText(Column::Number, QString::number(index + 1));
        item->setData(Column::Number, SortRole, index);
        item->setTextAlignment(Column::Number, Qt::AlignRight | Qt::AlignVCenter);
        fillRow(item, video);

        item->setData(0, VideoIndexRole, index);
        m_videos.push_back(video);
        added.push_back(video);
        items.push_back(item);
    }
    m_results->addTopLevelItems(items);

    loadDetails(added);
    applyLocalFilter();
    updateStatus();
    updateButtons();
}

void YouTubeWidget::updateStatus()
{
    const int total = static_cast<int>(m_videos.size());
    int visible{0};
    for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
        if(!m_results->topLevelItem(i)->isHidden()) {
            ++visible;
        }
    }

    QString text;
    if(total == 0) {
        text = tr("No results.");
    }
    else if(m_link.type == LinkType::Search) {
        text = tr("%n result(s) for \"%1\".", nullptr, total).arg(m_link.query);
    }
    else {
        const QString title = m_listTitle.isEmpty() ? describeLink(m_link) : m_listTitle;
        const bool onlyVideos
            = std::ranges::all_of(m_videos, [](const VideoInfo& video) { return video.kind == ItemKind::Video; });
        text = onlyVideos ? tr("%1: %n video(s).", nullptr, total).arg(title)
                          : tr("%1: %n result(s).", nullptr, total).arg(title);
    }
    if(visible < total) {
        text += u" "_s + tr("%n match(es) the filter.", nullptr, visible);
    }
    if(m_detailsPending > 0) {
        text += u" "_s + tr("Loading details…");
    }

    m_autoStatus = text;
    m_status->setText(text);
}

void YouTubeWidget::fillRow(QTreeWidgetItem* item, const VideoInfo& video)
{
    const auto alignRight = [item](int column) {
        item->setTextAlignment(column, Qt::AlignRight | Qt::AlignVCenter);
    };
    const auto setCount = [item, &alignRight](int column, qint64 count) {
        item->setText(column, compactCount(count));
        item->setData(column, SortRole, static_cast<qlonglong>(count));
        item->setToolTip(column, count >= 0 ? QLocale{}.toString(count) : QString{});
        alignRight(column);
    };

    // Rich text tooltip: wraps long descriptions and keeps text like "<3" from being read as markup
    QString tip = u"<b>%1</b>"_s.arg(video.title.toHtmlEscaped());
    if(!video.channel.isEmpty()) {
        tip += u"<br>"_s + video.channel.toHtmlEscaped();
    }
    if(!video.description.isEmpty()) {
        QString description = video.description.trimmed();
        if(description.size() > 600) {
            description = description.left(600) + u"…"_s;
        }
        tip += u"<br><br>"_s + description.toHtmlEscaped().replace(u'\n', u"<br>"_s);
    }
    const bool container = video.kind != ItemKind::Video;
    if(container) {
        tip += u"<br><br><i>%1</i>"_s.arg(tr("Double-click to open").toHtmlEscaped());
    }
    item->setText(Column::Title, video.title);
    item->setToolTip(Column::Title, u"<qt>"_s + tip + u"</qt>"_s);
    item->setIcon(Column::Title, container ? m_results->style()->standardIcon(QStyle::SP_DirIcon) : QIcon{});

    item->setText(Column::Channel, video.channel);
    item->setToolTip(Column::Channel, video.channel);

    if(container) {
        // What the row opens to (shown where a video's length would be)
        QString kind = video.categories;
        if(kind.isEmpty()) {
            switch(video.kind) {
                case ItemKind::Playlist:
                    kind = tr("Playlist");
                    break;
                case ItemKind::Channel:
                    kind = tr("Channel");
                    break;
                case ItemKind::Album:
                    kind = tr("Album");
                    break;
                case ItemKind::Artist:
                    kind = tr("Artist");
                    break;
                case ItemKind::Video:
                    break;
            }
        }
        item->setText(Column::Duration, kind);
        item->setData(Column::Duration, SortRole, qlonglong{0});
    }
    else {
        item->setText(Column::Duration, video.isLive ? tr("Live")
                                                     : (video.durationMs > 0 ? Utils::msToString(video.durationMs)
                                                                             : u""_s));
        item->setData(Column::Duration, SortRole, static_cast<qlonglong>(video.isLive ? 0 : video.durationMs));
    }
    alignRight(Column::Duration);

    setCount(Column::Views, video.viewCount);
    if(video.kind == ItemKind::Channel && video.viewCount >= 0) {
        item->setToolTip(Column::Views, tr("%1 subscribers").arg(QLocale{}.toString(video.viewCount)));
    }
    else if(!video.description.isEmpty() && video.kind == ItemKind::Artist) {
        item->setToolTip(Column::Views, video.description);
    }
    setCount(Column::Likes, video.likeCount);

    if(video.uploadDate.size() == 8) {
        item->setText(Column::Uploaded, u"%1-%2-%3"_s.arg(video.uploadDate.left(4), video.uploadDate.mid(4, 2),
                                                          video.uploadDate.mid(6, 2)));
        item->setData(Column::Uploaded, SortRole, video.uploadDate.toLongLong());
    }
    else if(video.uploadDate.size() == 4) {
        // Release year (YouTube Music)
        item->setText(Column::Uploaded, video.uploadDate);
        item->setData(Column::Uploaded, SortRole, video.uploadDate.toLongLong() * 10000);
    }
    else {
        item->setText(Column::Uploaded, {});
        item->setData(Column::Uploaded, SortRole, qlonglong{0});
    }

    item->setText(Column::AgeLimit, video.ageLimit > 0 ? u"%1+"_s.arg(video.ageLimit) : QString{});
    item->setData(Column::AgeLimit, SortRole, video.ageLimit);
    item->setToolTip(Column::AgeLimit,
                     video.ageLimit > 0 ? tr("Age-restricted: needs a signed-in, age-verified account") : QString{});

    item->setText(Column::Artist, video.artist);
    item->setText(Column::Album, video.album);
    item->setText(Column::Category, video.categories);

    QString audio = video.codec;
    if(video.bitrate > 0) {
        audio += (audio.isEmpty() ? u""_s : u" "_s) + tr("%1 kbps").arg(video.bitrate);
    }
    item->setText(Column::Audio, audio);
    item->setData(Column::Audio, SortRole, video.bitrate);
    QStringList audioTip;
    if(video.sampleRate > 0) {
        audioTip.push_back(tr("%1 kHz").arg(video.sampleRate / 1000.0, 0, 'g', 3));
    }
    if(video.channels == 1) {
        audioTip.push_back(tr("mono"));
    }
    else if(video.channels == 2) {
        audioTip.push_back(tr("stereo"));
    }
    else if(video.channels > 2) {
        audioTip.push_back(tr("%1 channels").arg(video.channels));
    }
    item->setToolTip(Column::Audio, audioTip.join(u", "_s));
}

void YouTubeWidget::loadDetails(const std::vector<VideoInfo>& videos)
{
    if(!config().fetchDetails) {
        return;
    }

    QStringList ids;
    for(const VideoInfo& video : videos) {
        if(video.kind == ItemKind::Video && !video.detailsLoaded && !video.isLive && isValidVideoId(video.id)) {
            ids.push_back(video.id);
        }
    }

    // Large result lists (hundreds of videos) would mean hundreds of yt-dlp runs and risk YouTube rate limits
    constexpr qsizetype MaxDetailsPerLoad = 100;
    if(ids.size() > MaxDetailsPerLoad) {
        ids.resize(MaxDetailsPerLoad);
    }

    const std::stop_token token = m_detailsStop.get_token();
    for(qsizetype i{0}; i < ids.size(); i += DetailsBatchSize) {
        const QStringList batch = ids.mid(i, DetailsBatchSize);
        auto* watcher           = new QFutureWatcher<std::vector<VideoInfo>>(this);
        ++m_detailsPending;
        QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher]() {
            watcher->deleteLater();
            --m_detailsPending;
            applyDetails(watcher->result());
            // Refresh the summary (drops "Loading details…") unless it now shows something else
            if(m_status->text() == m_autoStatus) {
                updateStatus();
            }
        });
        watcher->setFuture(QtConcurrent::run(&m_detailsPool, [batch, token]() { return fetchDetails(batch, token); }));
    }
}

void YouTubeWidget::applyDetails(const std::vector<VideoInfo>& details)
{
    for(const VideoInfo& detail : details) {
        for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = m_results->topLevelItem(i);
            const int index       = item->data(0, VideoIndexRole).toInt();
            if(index < 0 || std::cmp_greater_equal(index, m_videos.size()) || m_videos.at(index).id != detail.id) {
                continue;
            }
            VideoInfo& video = m_videos.at(index);
            VideoInfo merged = detail;
            if(merged.title.isEmpty()) {
                merged.title = video.title;
            }
            if(merged.channel.isEmpty()) {
                merged.channel = video.channel;
            }
            if(merged.viewCount < 0) {
                merged.viewCount = video.viewCount;
            }
            if(merged.durationMs == 0) {
                merged.durationMs = video.durationMs;
            }
            if(!video.track.isEmpty()) {
                // YouTube Music's song title, artist and album are cleaner than the video page's
                merged.title  = video.title;
                merged.track  = video.track;
                merged.artist = video.artist.isEmpty() ? merged.artist : video.artist;
                merged.album  = video.album.isEmpty() ? merged.album : video.album;
            }
            if(!video.channel.isEmpty()) {
                merged.channel = video.channel;
            }
            if(merged.channelId.isEmpty()) {
                merged.channelId = video.channelId;
            }
            merged.albumId = video.albumId;
            if(merged.uploadDate.isEmpty()) {
                merged.uploadDate = video.uploadDate;
            }
            video = merged;
            fillRow(item, video);
            break;
        }
    }
    applyLocalFilter();
}

void YouTubeWidget::applyLocalFilter()
{
    const QStringList words = m_filterEdit->text().split(u' ', Qt::SkipEmptyParts);
    for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = m_results->topLevelItem(i);
        const int index       = item->data(0, VideoIndexRole).toInt();
        if(index < 0 || std::cmp_greater_equal(index, m_videos.size())) {
            continue;
        }
        const VideoInfo& video = m_videos.at(index);
        const QString haystack
            = QStringList{video.title, video.channel, video.artist, video.album, video.categories}.join(u'\n');
        const bool match = std::ranges::all_of(
            words, [&haystack](const QString& word) { return haystack.contains(word, Qt::CaseInsensitive); });
        item->setHidden(!match);
    }
}

void YouTubeWidget::rebuildFilterMenu()
{
    QMenu* menu = m_filterButton->menu();
    menu->clear();

    const auto addGroup
        = [this, menu](const QString& title, const std::vector<std::pair<QString, int>>& options, int* target) {
              auto* heading = menu->addAction(title);
              heading->setEnabled(false);
              auto* group = new QActionGroup(menu);
              for(const auto& [label, value] : options) {
                  auto* action = menu->addAction(label);
                  action->setCheckable(true);
                  action->setChecked(*target == value);
                  group->addAction(action);
                  QObject::connect(action, &QAction::triggered, this, [this, target, value]() {
                      if(*target != value) {
                          *target = value;
                          filtersChanged();
                      }
                  });
              }
              menu->addSeparator();
          };

    addGroup(tr("Upload date"),
             {{tr("Any time"), 0},
              {tr("Last hour"), 1},
              {tr("Today"), 2},
              {tr("This week"), 3},
              {tr("This month"), 4},
              {tr("This year"), 5}},
             &m_filters.uploadDate);
    addGroup(tr("Duration"),
             {{tr("Any length"), 0}, {tr("Under 4 minutes"), 1}, {tr("4–20 minutes"), 3}, {tr("Over 20 minutes"), 2}},
             &m_filters.duration);
    addGroup(tr("Sort by (on YouTube)"),
             {{tr("Relevance"), 0}, {tr("Upload date"), 2}, {tr("View count"), 3}, {tr("Rating"), 1}},
             &m_filters.sort);

    auto* clear = menu->addAction(tr("&Clear filters"), this, [this]() {
        m_filters = {};
        filtersChanged();
    });
    clear->setEnabled(m_filters.activeCount() > 0);
}

void YouTubeWidget::filtersChanged()
{
    updateFilterButton();
    // Re-run the current search with the new filters (playlist and channel links aren't filtered)
    rerunSearch();
}

void YouTubeWidget::updateFilterButton()
{
    const int active = m_filters.activeCount();
    m_filterButton->setText(active > 0 ? tr("Filters (%1)").arg(active) : tr("Filters"));
    const bool videos = searchType() == SearchType::Videos;
    m_filterButton->setEnabled(videos);
    m_filterButton->setToolTip(videos ? tr("Filter YouTube searches by upload date or length, or sort them by date or views")
                                      : tr("Filters only apply to video searches"));
}

void YouTubeWidget::addDownloadActions(QMenu* menu)
{
    using Kind = YouTubeDownloader::Kind;

    auto* mp3
        = menu->addAction(tr("Download audio as &MP3"), this, [this]() { downloadSelected(Kind::Audio, u"mp3"_s); });
    mp3->setObjectName(u"YouTubeDownloadMp3"_s);
    auto* wav
        = menu->addAction(tr("Download audio as &WAV"), this, [this]() { downloadSelected(Kind::Audio, u"wav"_s); });
    wav->setObjectName(u"YouTubeDownloadWav"_s);
    wav->setStatusTip(tr("Uncompressed: about 10 MB per minute, and no better quality than the original"));

    const QString format = config().audioFormat.trimmed().toLower();
    if(format != "mp3"_L1 && format != "wav"_L1) {
        const QString name = (format.isEmpty() || format == "best"_L1) ? tr("original format") : format.toUpper();
        auto* other
            = menu->addAction(tr("Download audio (%1)").arg(name), this, [this]() { downloadSelected(Kind::Audio); });
        other->setObjectName(u"YouTubeDownloadAudio"_s);
    }

    auto* video = menu->addAction(tr("Download &video"), this, [this]() { downloadSelected(Kind::Video); });
    video->setObjectName(u"YouTubeDownloadVideo"_s);
}

void YouTubeWidget::updateButtons()
{
    const bool hasResults = !m_videos.empty();
    const bool selected   = !m_results->selectedItems().isEmpty();

    const bool loading = m_watcher->isRunning();
    m_moreButton->setVisible(isPaged(m_link));
    m_moreButton->setEnabled(
        hasResults && !loading && m_moreAvailable
        && (m_link.type != LinkType::Search || !isMusicSearch(m_link.searchType) || !m_continuation.isEmpty()));
    m_backButton->setVisible(!m_history.empty());
    m_backButton->setEnabled(!loading);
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
        items.removeIf([](const QTreeWidgetItem* item) { return item->isHidden(); });
        std::ranges::sort(items, [this](QTreeWidgetItem* a, QTreeWidgetItem* b) {
            return m_results->indexOfTopLevelItem(a) < m_results->indexOfTopLevelItem(b);
        });
    }
    else {
        for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
            if(!m_results->topLevelItem(i)->isHidden()) {
                items.push_back(m_results->topLevelItem(i));
            }
        }
    }
    return items;
}

std::vector<VideoInfo> YouTubeWidget::videosForRows(const QList<QTreeWidgetItem*>& rows, bool playableOnly) const
{
    std::vector<VideoInfo> videos;
    for(const QTreeWidgetItem* item : rows) {
        if(const VideoInfo* video = itemInfo(item); video && (!playableOnly || video->kind == ItemKind::Video)) {
            videos.push_back(*video);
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
    if(const auto container = selectedContainer()) {
        loadItemTracks(*container, [this](const TrackList& tracks, const QString& title) {
            m_trackSelection->startPlayback(tracks, 0);
            m_status->setText(tr("Playing \u201c%1\u201d.").arg(title));
        });
        return;
    }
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
    const VideoInfo* info = itemInfo(item);
    if(!info) {
        return;
    }
    if(info->kind != ItemKind::Video) {
        const QString title = info->title;
        openLink(linkForItem(*info), title);
        return;
    }
    // Play the videos of the result list (in the order shown, without rows hidden by the filter) from the chosen one
    QList<QTreeWidgetItem*> rows = rowsInViewOrder(false);
    rows.removeIf([this](const QTreeWidgetItem* row) {
        const VideoInfo* video = itemInfo(row);
        return !video || video->kind != ItemKind::Video;
    });
    const auto index = rows.indexOf(item);
    if(index < 0) {
        return;
    }
    TrackList tracks;
    for(const VideoInfo& video : videosForRows(rows)) {
        tracks.push_back(trackForVideo(video));
    }
    m_trackSelection->startPlayback(tracks, static_cast<int>(index));
}

void YouTubeWidget::addToCurrent()
{
    if(const auto container = selectedContainer()) {
        loadItemTracks(*container, [this](const TrackList& tracks, const QString& title) {
            m_playlistInteractor->tracksToCurrentPlaylist(tracks);
            m_status->setText(tr("Added %n track(s) from \u201c%1\u201d to the current playlist.", nullptr,
                                 static_cast<int>(tracks.size()))
                                  .arg(title));
        });
        return;
    }
    const TrackList tracks = tracksForRows(true);
    m_playlistInteractor->tracksToCurrentPlaylist(tracks);
    m_status->setText(tr("Added %n track(s) to the current playlist.", nullptr, static_cast<int>(tracks.size())));
}

void YouTubeWidget::sendToNew()
{
    if(const auto container = selectedContainer()) {
        loadItemTracks(*container, [this](const TrackList& tracks, const QString& title) {
            m_playlistInteractor->tracksToNewPlaylist(title, tracks, false);
            m_status->setText(
                tr("Sent %n track(s) to playlist \"%1\".", nullptr, static_cast<int>(tracks.size())).arg(title));
        });
        return;
    }
    const TrackList tracks = tracksForRows(true);
    QString name           = m_listTitle.trimmed();
    if(name.isEmpty()) {
        name = tr("YouTube");
    }
    m_playlistInteractor->tracksToNewPlaylist(name, tracks, false);
    m_status->setText(tr("Sent %n track(s) to playlist \"%1\".", nullptr, static_cast<int>(tracks.size())).arg(name));
}

void YouTubeWidget::downloadSelected(YouTubeDownloader::Kind kind, const QString& audioFormat)
{
    if(!m_downloader) {
        return;
    }
    const std::vector<VideoInfo> videos = videosForRows(rowsInViewOrder(true));
    if(videos.empty()) {
        m_status->setText(tr("Select the videos to download first."));
        return;
    }

    const Config cfg     = config();
    const QString folder = QDir::toNativeSeparators(kind == YouTubeDownloader::Kind::Audio ? audioDownloadDir(cfg)
                                                                                           : videoDownloadDir(cfg));
    if(!confirmDownload(videos, kind, audioFormat, folder)) {
        m_status->setText(tr("Download cancelled."));
        return;
    }

    const int queued = m_downloader->download(videos, kind, audioFormat);
    if(queued == 0) {
        m_status->setText(tr("Already downloading."));
        return;
    }
    if(kind == YouTubeDownloader::Kind::Audio && !audioFormat.isEmpty()) {
        m_status->setText(
            tr("Downloading %n video(s) as %1 to %2", nullptr, queued).arg(audioFormat.toUpper(), folder));
        return;
    }
    m_status->setText(kind == YouTubeDownloader::Kind::Audio
                          ? tr("Downloading audio of %n video(s) to %1", nullptr, queued).arg(folder)
                          : tr("Downloading %n video(s) to %1", nullptr, queued).arg(folder));
}

bool YouTubeWidget::confirmDownload(const std::vector<VideoInfo>& videos, YouTubeDownloader::Kind kind,
                                    const QString& audioFormat, const QString& folder)
{
    QString what;
    if(kind == YouTubeDownloader::Kind::Video) {
        what = tr("video");
    }
    else {
        QString format = audioFormat.isEmpty() ? config().audioFormat.trimmed().toLower() : audioFormat;
        what           = (format.isEmpty() || format == "best"_L1) ? tr("audio (original format)")
                                                                   : tr("audio as %1").arg(format.toUpper());
    }

    QString text = videos.size() == 1
                     ? tr("Download %1 of \u201c%2\u201d?").arg(what, videos.front().title)
                     : tr("Download %1 of %n videos?", nullptr, static_cast<int>(videos.size())).arg(what);
    text += u"\n\n"_s + tr("Save to: %1").arg(folder);

    const auto answer
        = QMessageBox::question(this, tr("Download from YouTube"), text, QMessageBox::Yes | QMessageBox::No,
                                QMessageBox::Yes);
    return answer == QMessageBox::Yes;
}

void YouTubeWidget::downloadContainer(const VideoInfo& item, YouTubeDownloader::Kind kind,
                                      const QString& audioFormat)
{
    if(!m_downloader) {
        return;
    }
    m_status->setText(tr("Listing \u201c%1\u201d for download…").arg(item.title));

    auto* watcher = new QFutureWatcher<ListResult>(this);
    QObject::connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, item, kind, audioFormat]() {
        watcher->deleteLater();
        const ListResult result = watcher->result();
        std::vector<VideoInfo> videos;
        std::ranges::copy_if(result.videos, std::back_inserter(videos),
                             [](const VideoInfo& video) { return video.kind == ItemKind::Video; });
        if(videos.empty()) {
            m_status->setText(result.error.isEmpty() ? tr("\u201c%1\u201d has no videos.").arg(item.title)
                                                     : tr("Failed: %1").arg(result.error));
            return;
        }
        if(!m_downloader) {
            return;
        }
        const QString folder = QDir::toNativeSeparators(YouTubeDownloader::folderFor(kind, item.title));
        if(!confirmDownload(videos, kind, audioFormat, folder)) {
            m_status->setText(tr("Download cancelled."));
            return;
        }
        const int queued = m_downloader->downloadToFolder(videos, kind, item.title, audioFormat);
        m_status->setText(queued == 0 ? tr("Already downloading.")
                                      : tr("Downloading %n video(s) to %1", nullptr, queued).arg(folder));
    });
    watcher->setFuture(QtConcurrent::run(
        [link = linkForItem(item), token = m_actionStop.get_token()]() { return listVideos(link, token); }));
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

    const std::vector<VideoInfo> videos = videosForRows(rowsInViewOrder(true), false);
    if(videos.empty()) {
        return;
    }
    const auto container = selectedContainer();
    const bool anyVideo
        = std::ranges::any_of(videos, [](const VideoInfo& video) { return video.kind == ItemKind::Video; });

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);

    if(container) {
        const VideoInfo item = *container;
        menu->addAction(tr("&Open"), this, [this, item]() { openLink(linkForItem(item), item.title); });
        menu->addAction(tr("&Play all"), this, &YouTubeWidget::playSelected);
        menu->addAction(tr("&Add all to current playlist"), this, &YouTubeWidget::addToCurrent);
        menu->addAction(tr("Send all to &new playlist"), this, &YouTubeWidget::sendToNew);

        using Kind     = YouTubeDownloader::Kind;
        auto* download = menu->addMenu(tr("&Download all to folder \u201c%1\u201d").arg(item.title));
        download->setEnabled(m_downloader != nullptr);
        download->addAction(tr("Audio as &MP3"), this,
                            [this, item]() { downloadContainer(item, Kind::Audio, u"mp3"_s); });
        download->addAction(tr("Audio as &WAV"), this,
                            [this, item]() { downloadContainer(item, Kind::Audio, u"wav"_s); });
        const QString format = config().audioFormat.trimmed().toLower();
        if(format != "mp3"_L1 && format != "wav"_L1) {
            const QString name = (format.isEmpty() || format == "best"_L1) ? tr("original format") : format.toUpper();
            download->addAction(tr("Audio (%1)").arg(name), this,
                                [this, item]() { downloadContainer(item, Kind::Audio); });
        }
        download->addAction(tr("&Videos"), this, [this, item]() { downloadContainer(item, Kind::Video); });
        menu->addSeparator();
    }
    else if(anyVideo) {
        menu->addAction(tr("&Play"), this, &YouTubeWidget::playSelected);
        menu->addAction(tr("&Add to current playlist"), this, &YouTubeWidget::addToCurrent);
        menu->addAction(tr("Send to &new playlist"), this, &YouTubeWidget::sendToNew);
        menu->addSeparator();
        addDownloadActions(menu);
        menu->addSeparator();
    }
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
        // Songs from YouTube Music link to their artist and album
        const bool music = !video.albumId.isEmpty() || video.kind == ItemKind::Album;
        if(!video.channelId.isEmpty() && video.kind != ItemKind::Channel && video.kind != ItemKind::Artist) {
            const QString name = video.channel.isEmpty() ? tr("channel") : video.channel;
            menu->addAction(music ? tr("Go to &artist (%1)").arg(name) : tr("Open c&hannel (%1)").arg(name), this,
                            [this, video, name]() {
                                openLink({.type = LinkType::Channel, .id = video.channelId}, name);
                            });
        }
        if(video.kind == ItemKind::Video && !video.albumId.isEmpty()) {
            const QString album = video.album.isEmpty() ? tr("album") : video.album;
            menu->addAction(tr("Go to al&bum (%1)").arg(album), this, [this, video, album]() {
                openLink({.type = LinkType::Playlist, .id = video.albumId}, album);
            });
        }
        if(!video.channel.isEmpty() && video.kind == ItemKind::Video) {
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
            const bool descending = column == Column::Views || column == Column::Uploaded || column == Column::Likes
                                 || column == Column::AgeLimit || column == Column::Audio;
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
    QString type = tr("Video");
    if(job->kind == YouTubeDownloader::Kind::Audio) {
        const QString format = job->audioFormat.isEmpty() ? config().audioFormat.trimmed().toLower() : job->audioFormat;
        type                 = (format.isEmpty() || format == "best"_L1) ? tr("Audio") : format.toUpper();
    }
    item->setText(DownloadColumn::DownloadType, type);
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
