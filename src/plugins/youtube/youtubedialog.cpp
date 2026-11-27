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

#include "youtubedialog.h"

#include <gui/playlist/playlistinteractor.h>
#include <gui/trackselectioncontroller.h>
#include <utils/stringutils.h>

#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

using namespace Qt::StringLiterals;

constexpr int VideoIndexRole = Qt::UserRole + 1;

namespace Fooyin::YouTube {
YouTubeDialog::YouTubeDialog(PlaylistInteractor* playlistInteractor, TrackSelectionController* trackSelection,
                             QWidget* parent)
    : QDialog{parent}
    , m_playlistInteractor{playlistInteractor}
    , m_trackSelection{trackSelection}
    , m_input{new QLineEdit(this)}
    , m_searchButton{new QPushButton(tr("&Search"), this)}
    , m_results{new QTreeWidget(this)}
    , m_status{new QLabel(this)}
    , m_moreButton{new QPushButton(tr("&More results"), this)}
    , m_playButton{new QPushButton(tr("&Play"), this)}
    , m_addButton{new QPushButton(tr("&Add to current playlist"), this)}
    , m_newPlaylistButton{new QPushButton(tr("Send to &new playlist"), this)}
    , m_watcher{new QFutureWatcher<ListResult>(this)}
{
    setWindowTitle(tr("YouTube"));
    setObjectName(u"YouTubeDialog"_s);

    m_input->setObjectName(u"YouTubeSearchInput"_s);
    m_input->setPlaceholderText(tr("Search YouTube, or paste a video, playlist or channel link"));
    m_input->setClearButtonEnabled(true);
    m_input->setAccessibleName(tr("YouTube search"));
    m_searchButton->setObjectName(u"YouTubeSearchButton"_s);
    m_searchButton->setDefault(true);

    m_results->setObjectName(u"YouTubeResults"_s);
    m_results->setAccessibleName(tr("YouTube results"));
    m_results->setRootIsDecorated(false);
    m_results->setUniformRowHeights(true);
    m_results->setAlternatingRowColors(true);
    m_results->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_results->setHeaderLabels({tr("Title"), tr("Channel"), tr("Duration")});
    m_results->header()->setStretchLastSection(false);
    m_results->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_results->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_results->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_results->header()->resizeSection(1, 200);

    m_status->setObjectName(u"YouTubeStatus"_s);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setWordWrap(true);

    m_playButton->setObjectName(u"YouTubePlayButton"_s);
    m_addButton->setObjectName(u"YouTubeAddButton"_s);
    m_newPlaylistButton->setObjectName(u"YouTubeNewPlaylistButton"_s);
    m_moreButton->setObjectName(u"YouTubeMoreButton"_s);

    auto* searchRow = new QHBoxLayout();
    searchRow->addWidget(m_input, 1);
    searchRow->addWidget(m_searchButton);

    auto* buttonRow = new QHBoxLayout();
    buttonRow->addWidget(m_moreButton);
    buttonRow->addStretch();
    buttonRow->addWidget(m_playButton);
    buttonRow->addWidget(m_addButton);
    buttonRow->addWidget(m_newPlaylistButton);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(searchRow);
    layout->addWidget(m_results, 1);
    layout->addWidget(m_status);
    layout->addLayout(buttonRow);

    QObject::connect(m_searchButton, &QPushButton::clicked, this, &YouTubeDialog::runInput);
    QObject::connect(m_input, &QLineEdit::returnPressed, this, &YouTubeDialog::runInput);
    QObject::connect(m_moreButton, &QPushButton::clicked, this, [this]() {
        if(m_link.type != LinkType::Search) {
            return;
        }
        Link next  = m_link;
        next.limit = m_link.limit > 0 ? m_link.limit : config().searchResults;
        next.pos   = static_cast<int>(m_videos.size());
        startList(next, true);
    });
    QObject::connect(m_playButton, &QPushButton::clicked, this, &YouTubeDialog::playSelected);
    QObject::connect(m_addButton, &QPushButton::clicked, this, &YouTubeDialog::addToCurrent);
    QObject::connect(m_newPlaylistButton, &QPushButton::clicked, this, &YouTubeDialog::sendToNew);
    QObject::connect(m_results, &QTreeWidget::itemDoubleClicked, this, &YouTubeDialog::playItem);
    QObject::connect(m_results, &QTreeWidget::itemSelectionChanged, this, &YouTubeDialog::updateButtons);
    QObject::connect(m_watcher, &QFutureWatcherBase::finished, this, &YouTubeDialog::listFinished);

    m_status->setText(tr("Results can be played directly, or added to playlists. Uses yt-dlp: %1")
                          .arg(QDir::toNativeSeparators(ytdlpExecutable())));
    updateButtons();
}

YouTubeDialog::~YouTubeDialog()
{
    m_stop.request_stop();
    m_watcher->waitForFinished();
}

void YouTubeDialog::setInput(const QString& text)
{
    m_input->setText(text);
}

QSize YouTubeDialog::sizeHint() const
{
    return {860, 560};
}

void YouTubeDialog::runInput()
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

void YouTubeDialog::startList(const Link& link, bool append)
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

void YouTubeDialog::listFinished()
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
        auto* item = new QTreeWidgetItem();
        item->setText(0, video.title);
        item->setToolTip(0, video.title);
        item->setText(1, video.channel);
        item->setText(2, video.isLive ? tr("Live") : (video.durationMs > 0 ? Utils::msToString(video.durationMs) : u""_s));
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        item->setData(0, VideoIndexRole, static_cast<int>(m_videos.size()));
        m_videos.push_back(video);
        items.push_back(item);
    }
    m_results->addTopLevelItems(items);

    if(m_videos.empty()) {
        m_status->setText(tr("No results."));
    }
    else if(m_link.type == LinkType::Search) {
        m_status->setText(tr("%n result(s) for \"%1\". Double-click to play.", nullptr, static_cast<int>(m_videos.size()))
                              .arg(m_link.query));
    }
    else {
        m_status->setText(tr("%1: %n video(s). Double-click to play.", nullptr, static_cast<int>(m_videos.size()))
                              .arg(m_listTitle.isEmpty() ? describeLink(m_link) : m_listTitle));
    }

    updateButtons();
}

void YouTubeDialog::updateButtons()
{
    const bool hasResults = !m_videos.empty();
    m_moreButton->setVisible(m_link.type == LinkType::Search);
    m_moreButton->setEnabled(hasResults && !m_watcher->isRunning());
    m_playButton->setEnabled(hasResults);
    m_addButton->setEnabled(hasResults);
    m_newPlaylistButton->setEnabled(hasResults);

    const bool selected = !m_results->selectedItems().isEmpty();
    m_addButton->setText(selected ? tr("&Add selected to current playlist") : tr("&Add all to current playlist"));
    m_newPlaylistButton->setText(selected ? tr("Send selected to &new playlist") : tr("Send all to &new playlist"));
}

TrackList YouTubeDialog::tracksForRows(bool selectedOnly) const
{
    TrackList tracks;
    QList<QTreeWidgetItem*> items;
    if(selectedOnly) {
        items = m_results->selectedItems();
        std::ranges::sort(items, [this](QTreeWidgetItem* a, QTreeWidgetItem* b) {
            return m_results->indexOfTopLevelItem(a) < m_results->indexOfTopLevelItem(b);
        });
    }
    if(items.isEmpty()) {
        for(int i{0}; i < m_results->topLevelItemCount(); ++i) {
            items.push_back(m_results->topLevelItem(i));
        }
    }

    for(const QTreeWidgetItem* item : items) {
        const int index = item->data(0, VideoIndexRole).toInt();
        if(index >= 0 && std::cmp_less(index, m_videos.size())) {
            tracks.push_back(trackForVideo(m_videos.at(index)));
        }
    }
    return tracks;
}

void YouTubeDialog::playSelected()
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

void YouTubeDialog::playItem(QTreeWidgetItem* item)
{
    if(!item) {
        return;
    }
    // Play the whole result list starting at the chosen video, like a playlist
    const TrackList tracks = tracksForRows(false);
    m_trackSelection->startPlayback(tracks, m_results->indexOfTopLevelItem(item));
}

void YouTubeDialog::addToCurrent()
{
    const TrackList tracks = tracksForRows(true);
    m_playlistInteractor->tracksToCurrentPlaylist(tracks);
    m_status->setText(tr("Added %n track(s) to the current playlist.", nullptr, static_cast<int>(tracks.size())));
}

void YouTubeDialog::sendToNew()
{
    const TrackList tracks = tracksForRows(true);
    QString name           = m_listTitle.trimmed();
    if(name.isEmpty()) {
        name = tr("YouTube");
    }
    m_playlistInteractor->tracksToNewPlaylist(name, tracks, false);
    m_status->setText(tr("Sent %n track(s) to playlist \"%1\".", nullptr, static_cast<int>(tracks.size())).arg(name));
}
} // namespace Fooyin::YouTube

#include "moc_youtubedialog.cpp"
