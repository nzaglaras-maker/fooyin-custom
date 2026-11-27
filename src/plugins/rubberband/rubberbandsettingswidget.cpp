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

#include "rubberbandsettingswidget.h"

#include <gui/widgets/doubleslidereditor.h>

#include <QCheckBox>
#include <QCoreApplication>
#include <QSignalBlocker>
#include <QTimerEvent>
#include <QVBoxLayout>

constexpr auto PreviewDebounceMs = 32;

namespace Fooyin::RubberBand {
RubberBandControls::RubberBandControls(QWidget* parent)
    : QWidget{parent}
    , m_tempo{new DoubleSliderEditor(tr("Tempo"), this)}
    , m_pitch{new DoubleSliderEditor(tr("Pitch"), this)}
    , m_finer{new QCheckBox(tr("High quality (R3 engine, more CPU)"), this)}
    , m_formants{new QCheckBox(tr("Preserve formants (natural voices when pitch-shifting)"), this)}
{
    m_tempo->setRange(TempoMin, TempoMax);
    m_tempo->setSingleStep(0.01);
    m_tempo->setSuffix(QStringLiteral("×"));
    m_tempo->setValue(1.0);

    m_pitch->setRange(PitchMin, PitchMax);
    m_pitch->setSingleStep(0.1);
    m_pitch->setSuffix(QStringLiteral(" st"));
    m_pitch->setValue(0.0);

    m_finer->setChecked(true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->addWidget(m_tempo);
    layout->addWidget(m_pitch);
    layout->addWidget(m_finer);
    layout->addWidget(m_formants);
    layout->addStretch();

    QObject::connect(m_tempo, &DoubleSliderEditor::valueChanged, this, &RubberBandControls::changed);
    QObject::connect(m_pitch, &DoubleSliderEditor::valueChanged, this, &RubberBandControls::changed);
    QObject::connect(m_finer, &QCheckBox::toggled, this, &RubberBandControls::changed);
    QObject::connect(m_formants, &QCheckBox::toggled, this, &RubberBandControls::changed);
}

RubberBandSettings RubberBandControls::settings() const
{
    return {.tempo            = m_tempo->value(),
            .pitchSemitones   = m_pitch->value(),
            .finerEngine      = m_finer->isChecked(),
            .preserveFormants = m_formants->isChecked()};
}

void RubberBandControls::setSettings(const RubberBandSettings& settings)
{
    const QSignalBlocker tempoBlocker{m_tempo};
    const QSignalBlocker pitchBlocker{m_pitch};
    const QSignalBlocker finerBlocker{m_finer};
    const QSignalBlocker formantBlocker{m_formants};

    m_tempo->setValue(settings.tempo);
    m_pitch->setValue(settings.pitchSemitones);
    m_finer->setChecked(settings.finerEngine);
    m_formants->setChecked(settings.preserveFormants);
}

void RubberBandControls::setControlsEnabled(bool enabled)
{
    m_tempo->setEnabled(enabled);
    m_pitch->setEnabled(enabled);
    m_finer->setEnabled(enabled);
    m_formants->setEnabled(enabled);
}

RubberBandLayoutEditor::RubberBandLayoutEditor(QWidget* parent)
    : DspLayoutEditor{parent}
    , m_enabled{new QCheckBox(tr("Enabled"), this)}
    , m_controls{new RubberBandControls(this)}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 0);
    layout->addWidget(m_enabled);
    layout->addWidget(m_controls);

    // One click switches Rubber Band on (adding it to the DSP chain if needed) or off
    QObject::connect(m_enabled, &QCheckBox::toggled, this, &DspLayoutEditor::enabledStateChangeRequested);

    QObject::connect(m_controls, &RubberBandControls::changed, this,
                     [this]() { m_previewTimer.start(PreviewDebounceMs, this); });
}

void RubberBandLayoutEditor::loadSettings(const QByteArray& settings)
{
    RubberBandSettings loaded;
    loaded.load(settings);
    m_controls->setSettings(loaded);
}

QByteArray RubberBandLayoutEditor::saveSettings() const
{
    return m_controls->settings().save();
}

void RubberBandLayoutEditor::setControlsEnabled(bool enabled)
{
    const QSignalBlocker blocker{m_enabled};
    m_enabled->setChecked(enabled);
    m_controls->setControlsEnabled(enabled);
}

void RubberBandLayoutEditor::restoreDefaults()
{
    m_controls->setSettings({});
    Q_EMIT previewSettingsChanged(saveSettings());
}

void RubberBandLayoutEditor::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_previewTimer.timerId()) {
        m_previewTimer.stop();
        Q_EMIT previewSettingsChanged(saveSettings());
        return;
    }
    DspLayoutEditor::timerEvent(event);
}

RubberBandSettingsDialog::RubberBandSettingsDialog(QWidget* parent)
    : DspSettingsDialog{parent}
    , m_controls{new RubberBandControls(this)}
{
    contentLayout()->addWidget(m_controls);
    QObject::connect(m_controls, &RubberBandControls::changed, this,
                     [this]() { m_previewTimer.start(PreviewDebounceMs, this); });
}

void RubberBandSettingsDialog::loadSettings(const QByteArray& settings)
{
    RubberBandSettings loaded;
    loaded.load(settings);
    m_controls->setSettings(loaded);
}

QByteArray RubberBandSettingsDialog::saveSettings() const
{
    return m_controls->settings().save();
}

void RubberBandSettingsDialog::restoreDefaults()
{
    m_controls->setSettings({});
    publishPreviewSettings();
}

void RubberBandSettingsDialog::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_previewTimer.timerId()) {
        m_previewTimer.stop();
        publishPreviewSettings();
        return;
    }
    DspSettingsDialog::timerEvent(event);
}

QString RubberBandSettingsProvider::id() const
{
    return RubberBandDsp::staticId();
}

QString RubberBandSettingsProvider::displayName() const
{
    return QCoreApplication::translate("Fooyin::RubberBand::RubberBandSettingsProvider", "Rubber Band Tempo/Pitch");
}

bool RubberBandSettingsProvider::showAsLayoutWidget() const
{
    return true;
}

bool RubberBandSettingsProvider::showAsToolbarWidget() const
{
    return false;
}

DspLayoutEditor* RubberBandSettingsProvider::createLayoutEditor(QWidget* parent)
{
    return new RubberBandLayoutEditor(parent);
}

DspSettingsDialog* RubberBandSettingsProvider::createSettingsWidget(QWidget* parent)
{
    return new RubberBandSettingsDialog(parent);
}
} // namespace Fooyin::RubberBand
