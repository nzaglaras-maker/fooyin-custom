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

#include "rubberbanddsp.h"

#include <gui/dsp/dsplayouteditor.h>
#include <gui/dsp/dspsettingsdialog.h>
#include <gui/dsp/dspsettingsprovider.h>

#include <QBasicTimer>

class QCheckBox;

namespace Fooyin {
class DoubleSliderEditor;
}

namespace Fooyin::RubberBand {
//! Tempo/pitch sliders plus quality options, shared by the panel and the settings dialog.
class RubberBandControls : public QWidget
{
    Q_OBJECT

public:
    explicit RubberBandControls(QWidget* parent = nullptr);

    [[nodiscard]] RubberBandSettings settings() const;
    void setSettings(const RubberBandSettings& settings);
    void setControlsEnabled(bool enabled);

Q_SIGNALS:
    void changed();

private:
    DoubleSliderEditor* m_tempo;
    DoubleSliderEditor* m_pitch;
    QCheckBox* m_finer;
    QCheckBox* m_formants;
};

//! Panel for the layout (the "tempo" tab): changes apply live while playing.
class RubberBandLayoutEditor : public DspLayoutEditor
{
    Q_OBJECT

public:
    explicit RubberBandLayoutEditor(QWidget* parent = nullptr);

    void loadSettings(const QByteArray& settings) override;
    [[nodiscard]] QByteArray saveSettings() const override;
    void setControlsEnabled(bool enabled) override;
    void restoreDefaults() override;

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    QCheckBox* m_enabled;
    RubberBandControls* m_controls;
    QBasicTimer m_previewTimer;
};

class RubberBandSettingsDialog : public DspSettingsDialog
{
    Q_OBJECT

public:
    explicit RubberBandSettingsDialog(QWidget* parent = nullptr);

    void loadSettings(const QByteArray& settings) override;
    [[nodiscard]] QByteArray saveSettings() const override;

protected:
    void restoreDefaults() override;
    void timerEvent(QTimerEvent* event) override;

private:
    RubberBandControls* m_controls;
    QBasicTimer m_previewTimer;
};

class RubberBandSettingsProvider : public DspSettingsProvider
{
public:
    [[nodiscard]] QString id() const override;
    [[nodiscard]] QString displayName() const override;
    [[nodiscard]] bool showAsLayoutWidget() const override;
    [[nodiscard]] bool showAsToolbarWidget() const override;
    [[nodiscard]] DspLayoutEditor* createLayoutEditor(QWidget* parent) override;
    DspSettingsDialog* createSettingsWidget(QWidget* parent) override;
};
} // namespace Fooyin::RubberBand
