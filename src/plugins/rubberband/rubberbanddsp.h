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

#include <core/engine/dsp/dspnode.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace RubberBand {
class RubberBandStretcher;
}

namespace Fooyin::RubberBand {
//! Settings shared by the DSP node and its editors.
struct RubberBandSettings
{
    double tempo{1.0};          //!< Speed factor, 1.0 = unchanged
    double pitchSemitones{0.0}; //!< Pitch shift in semitones
    bool finerEngine{true};     //!< R3 "finer" engine (higher quality, more CPU) vs R2 "faster"
    bool preserveFormants{false};

    [[nodiscard]] QByteArray save() const;
    bool load(const QByteArray& data);
    [[nodiscard]] bool isNeutral() const;
};

constexpr double TempoMin = 0.25;
constexpr double TempoMax = 4.0;
constexpr double PitchMin = -24.0;
constexpr double PitchMax = 24.0;

/*!
 * Time-stretching and pitch-shifting DSP using the Rubber Band Library
 * (realtime mode), equivalent to foobar2000's Rubber Band DSP.
 */
class RubberBandDsp : public DspNode
{
public:
    RubberBandDsp();
    ~RubberBandDsp() override;

    [[nodiscard]] static QString staticId();

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString id() const override;
    [[nodiscard]] bool supportsLiveSettings() const override;

    [[nodiscard]] AudioFormat outputFormat(const AudioFormat& input) const override;
    void prepare(const AudioFormat& format) override;
    void process(ProcessingBufferList& chunks) override;
    void reset() override;
    void flush(ProcessingBufferList& chunks, FlushMode mode) override;
    [[nodiscard]] int latencyFrames() const override;

    [[nodiscard]] QByteArray saveSettings() const override;
    bool loadSettings(const QByteArray& preset) override;

private:
    void recreateStretcher();
    void applyPendingSettings();
    void resetTiming();
    void processBuffer(const ProcessingBuffer& buffer, ProcessingBufferList& output);
    void drain(ProcessingBufferList& output);

    AudioFormat m_format;
    std::unique_ptr<::RubberBand::RubberBandStretcher> m_stretcher;

    // Written by the settings side, applied on the audio thread
    std::atomic<double> m_pendingTempo;
    std::atomic<double> m_pendingPitch;
    std::atomic<bool> m_pendingFiner;
    std::atomic<bool> m_pendingFormants;

    RubberBandSettings m_active;
    bool m_bypass{true};
    size_t m_discardFrames{0};

    std::vector<std::vector<float>> m_planarIn;
    std::vector<std::vector<float>> m_planarOut;
    std::vector<float*> m_inPtrs;
    std::vector<float*> m_outPtrs;

    bool m_hasOutputCursor{false};
    uint64_t m_outputCursorNs{0};
    double m_outputCursorFracNs{0.0};
    double m_inputSourceFrameNs{0.0};
};
} // namespace Fooyin::RubberBand
