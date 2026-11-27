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

#include "keybpmpage.h"

#include <utils/settings/settingsmanager.h>

#include <QCheckBox>
#include <QGroupBox>
#include <QLabel>
#include <QVBoxLayout>

namespace Fooyin::KeyBpm {
class KeyBpmPageWidget : public SettingsPageWidget
{
    Q_OBJECT

public:
    explicit KeyBpmPageWidget(SettingsManager* settings);

    void load() override;
    void apply() override;
    void reset() override;

private:
    SettingsManager* m_settings;
    QCheckBox* m_autoAnalyse;
    QCheckBox* m_ignoreFileTags;
};

KeyBpmPageWidget::KeyBpmPageWidget(SettingsManager* settings)
    : m_settings{settings}
    , m_autoAnalyse{new QCheckBox(tr("Automatically detect BPM and key of the playing track"), this)}
    , m_ignoreFileTags{new QCheckBox(tr("Re-analyse tracks whose files already have BPM and key tags"), this)}
{
    m_autoAnalyse->setToolTip(tr("Analyses each track in the background when it starts playing, if it has no "
                                 "BPM or key yet"));
    m_ignoreFileTags->setToolTip(tr("By default, BPM and key tags already in a file (e.g. from Mixed In Key) are used "
                                    "as they are"));

    auto* group       = new QGroupBox(tr("Detection"), this);
    auto* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(m_autoAnalyse);
    groupLayout->addWidget(m_ignoreFileTags);

    auto* info = new QLabel(
        tr("Results are saved in fooyin's library only; your music files are never changed.\n"
           "Use them in scripts and columns as %bpm%, %camelot% (e.g. 8A), %keyname% (e.g. A minor) and "
           "%initialkey% (e.g. Am).\n"
           "To analyse other tracks, select them and choose Utilities → Analyse BPM & key."),
        this);
    info->setWordWrap(true);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(group);
    layout->addWidget(info);
    layout->addStretch();
}

void KeyBpmPageWidget::load()
{
    m_autoAnalyse->setChecked(m_settings->fileValue(AutoAnalyseSetting, true).toBool());
    m_ignoreFileTags->setChecked(m_settings->fileValue(IgnoreFileTagsSetting, false).toBool());
}

void KeyBpmPageWidget::apply()
{
    m_settings->fileSet(AutoAnalyseSetting, m_autoAnalyse->isChecked());
    m_settings->fileSet(IgnoreFileTagsSetting, m_ignoreFileTags->isChecked());
}

void KeyBpmPageWidget::reset()
{
    m_settings->fileRemove(AutoAnalyseSetting);
    m_settings->fileRemove(IgnoreFileTagsSetting);
}

KeyBpmPage::KeyBpmPage(SettingsManager* settings, QObject* parent)
    : SettingsPage{settings->settingsDialog(), parent}
{
    setId(KeyBpmPageId);
    setName(tr("BPM & Key"));
    setCategory({tr("Library"), tr("BPM & Key")});
    setWidgetCreator([settings] { return new KeyBpmPageWidget(settings); });
}
} // namespace Fooyin::KeyBpm

#include "keybpmpage.moc"
#include "moc_keybpmpage.cpp"
