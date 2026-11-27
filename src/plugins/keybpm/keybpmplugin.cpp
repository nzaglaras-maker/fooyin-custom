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

#include "keybpmplugin.h"

#include "keybpmpage.h"

#include <core/library/musiclibrary.h>
#include <core/player/playercontroller.h>
#include <gui/guiconstants.h>
#include <gui/trackselectioncontroller.h>
#include <utils/settings/settingsmanager.h>

#include <QAction>
#include <QLoggingCategory>
#include <QMenu>
#include <QtConcurrentRun>

Q_DECLARE_LOGGING_CATEGORY(KEYBPM)

using namespace Qt::StringLiterals;

namespace Fooyin::KeyBpm {
namespace {
QString firstTag(const Track& track, const char* tag)
{
    const QStringList values = track.extraTag(QString::fromLatin1(tag));
    return values.isEmpty() ? QString{} : values.constFirst().trimmed();
}

//! Sets @p tag to @p value; returns true if the track changed
bool setTag(Track& track, const char* tag, const QString& value)
{
    const auto name = QString::fromLatin1(tag);
    if(value.isEmpty() || firstTag(track, tag) == value) {
        return false;
    }
    track.replaceExtraTag(name, value);
    return true;
}

bool setKeyTags(Track& track, const MusicalKey& key, bool replaceKey)
{
    if(!key.isValid()) {
        return false;
    }
    bool changed{false};
    if(replaceKey || firstTag(track, KeyTag).isEmpty()) {
        changed |= setTag(track, KeyTag, key.shortName());
    }
    changed |= setTag(track, CamelotTag, key.camelot());
    changed |= setTag(track, KeyNameTag, key.longName());
    return changed;
}

QString formatBpm(double bpm)
{
    // Whole numbers like Mixed In Key; keep one decimal only for genuinely fractional tempos
    const double rounded = std::round(bpm);
    return std::abs(bpm - rounded) < 0.25 ? QString::number(static_cast<int>(rounded)) : QString::number(bpm, 'f', 1);
}
} // namespace

KeyBpmPlugin::KeyBpmPlugin()
    : m_cancel{std::make_shared<std::atomic<bool>>(false)}
{ }

KeyBpmPlugin::~KeyBpmPlugin() = default;

void KeyBpmPlugin::initialise(const CorePluginContext& context)
{
    m_audioLoader      = context.audioLoader;
    m_library          = context.library;
    m_playerController = context.playerController;
    m_settings         = context.settingsManager;

    m_watcher = new QFutureWatcher<std::optional<AnalysisResult>>(this);
    QObject::connect(m_watcher, &QFutureWatcherBase::finished, this, [this]() {
        if(!m_current) {
            return;
        }
        const Job job = *m_current;
        m_current.reset();
        finishJob(job, m_watcher->future().result());
        startNext();
    });

    QObject::connect(m_playerController, &PlayerController::currentTrackChanged, this,
                     &KeyBpmPlugin::playingTrackChanged);
}

void KeyBpmPlugin::initialise(const GuiPluginContext& context)
{
    m_selectionController = context.trackSelection;

    new KeyBpmPage(m_settings, this);

    auto* analyseAction = new QAction(tr("Analyse BPM && key"), this);
    analyseAction->setStatusTip(tr("Detect the tempo and musical key of the selected tracks"));
    QObject::connect(analyseAction, &QAction::triggered, this, &KeyBpmPlugin::analyseSelection);

    m_selectionController->registerTrackContextAction(
        this, TrackContextMenuArea::Track, Constants::Menus::Context::Utilities, "KeyBpm.Analyse",
        analyseAction->text(), [analyseAction](QMenu* menu, const TrackSelection& selection) {
            analyseAction->setEnabled(std::ranges::any_of(
                selection.tracks, [](const Track& track) { return track.isInDatabase(); }));
            menu->addAction(analyseAction);
        });

    // The playing track at startup won't emit currentTrackChanged
    playingTrackChanged(m_playerController->currentTrack());
}

void KeyBpmPlugin::shutdown()
{
    m_queue.clear();
    m_queuedIds.clear();
    m_cancel->store(true);
    if(m_watcher) {
        m_watcher->waitForFinished();
    }
}

void KeyBpmPlugin::playingTrackChanged(const Track& track)
{
    if(!track.isValid() || !track.isInDatabase()) {
        return;
    }
    if(!m_settings->fileValue(AutoAnalyseSetting, true).toBool()) {
        return;
    }
    requestTrack(track, m_settings->fileValue(IgnoreFileTagsSetting, false).toBool(), true);
}

void KeyBpmPlugin::analyseSelection()
{
    const TrackList tracks = m_selectionController->selectedTracks();
    for(const Track& track : tracks) {
        if(track.isInDatabase()) {
            requestTrack(track, true, false);
        }
    }
}

void KeyBpmPlugin::requestTrack(const Track& track, bool force, bool urgent)
{
    const int id = track.id();
    if(m_queuedIds.contains(id) || (m_current && m_current->trackId == id)) {
        return;
    }

    if(!force) {
        Track updated{track};
        if(completeFromExistingTags(updated)) {
            return;
        }
    }

    if(urgent) {
        m_queue.push_front({.trackId = id, .force = force});
    }
    else {
        m_queue.push_back({.trackId = id, .force = force});
    }
    m_queuedIds.insert(id);
    startNext();
}

bool KeyBpmPlugin::completeFromExistingTags(Track& track) const
{
    const bool hasBpm = foldBpm(firstTag(track, BpmTag).toDouble()) > 0.0;
    const MusicalKey key{MusicalKey::fromText(firstTag(track, KeyTag))};

    if(!hasBpm || !key.isValid()) {
        return false;
    }

    // Already tagged (e.g. by Mixed In Key or a previous run): just add the Camelot display tags
    if(setKeyTags(track, key, false)) {
        m_library->updateTrackMetadata({track});
    }
    return true;
}

void KeyBpmPlugin::startNext()
{
    if(m_current || m_queue.empty() || m_cancel->load()) {
        return;
    }

    const Job job = m_queue.front();
    m_queue.pop_front();
    m_queuedIds.erase(job.trackId);

    const Track track = m_library->trackForId(job.trackId);
    if(!track.isValid()) {
        startNext();
        return;
    }

    m_current = job;
    qCInfo(KEYBPM) << "Analysing BPM and key of" << track.filepath();

    auto loader = m_audioLoader;
    auto cancel = m_cancel;
    m_watcher->setFuture(QtConcurrent::run(
        [loader, cancel, track]() -> std::optional<AnalysisResult> { return analyseTrack(*loader, track, *cancel); }));
}

void KeyBpmPlugin::finishJob(const Job& job, const std::optional<AnalysisResult>& result)
{
    if(!result || m_cancel->load()) {
        return;
    }

    // Re-read the track so edits made while analysing aren't lost
    Track track = m_library->trackForId(job.trackId);
    if(!track.isValid()) {
        return;
    }

    bool changed{false};
    if(result->bpm > 0.0 && (job.force || firstTag(track, BpmTag).isEmpty())) {
        changed |= setTag(track, BpmTag, formatBpm(result->bpm));
    }
    changed |= setKeyTags(track, result->key, job.force);

    if(changed) {
        m_library->updateTrackMetadata({track});
    }
}
} // namespace Fooyin::KeyBpm

#include "moc_keybpmplugin.cpp"
