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

#include "rubberbanddsp.h"

#include <rubberband/RubberBandStretcher.h>
#include <utils/timeconstants.h>

#include <QDataStream>
#include <QIODevice>
#include <QLoggingCategory>

#include <algorithm>
#include <cmath>

Q_LOGGING_CATEGORY(RUBBERBAND, "fy.rubberband")

using RubberBandStretcher = ::RubberBand::RubberBandStretcher;

namespace {
constexpr quint32 PresetVersion = 1;
constexpr size_t MaxBlockFrames = 4096;
constexpr int MaxSampleRate     = 384000;
constexpr double MinRateScale   = 0.01;

double pitchScale(double semitones)
{
    return std::pow(2.0, semitones / 12.0);
}
} // namespace

namespace Fooyin::RubberBand {
QByteArray RubberBandSettings::save() const
{
    QByteArray data;
    QDataStream stream{&data, QIODevice::WriteOnly};
    stream.setVersion(QDataStream::Qt_6_0);
    stream << PresetVersion << tempo << pitchSemitones << finerEngine << preserveFormants;
    return data;
}

bool RubberBandSettings::load(const QByteArray& data)
{
    if(data.isEmpty()) {
        return false;
    }

    QDataStream stream{data};
    stream.setVersion(QDataStream::Qt_6_0);

    quint32 version{0};
    RubberBandSettings loaded;
    stream >> version;
    if(version != PresetVersion) {
        return false;
    }
    stream >> loaded.tempo >> loaded.pitchSemitones >> loaded.finerEngine >> loaded.preserveFormants;
    if(stream.status() != QDataStream::Ok) {
        return false;
    }

    tempo            = std::clamp(loaded.tempo, TempoMin, TempoMax);
    pitchSemitones   = std::clamp(loaded.pitchSemitones, PitchMin, PitchMax);
    finerEngine      = loaded.finerEngine;
    preserveFormants = loaded.preserveFormants;
    return true;
}

bool RubberBandSettings::isNeutral() const
{
    return std::abs(tempo - 1.0) < 0.0001 && std::abs(pitchSemitones) < 0.0001;
}

RubberBandDsp::RubberBandDsp()
    : m_pendingTempo{1.0}
    , m_pendingPitch{0.0}
    , m_pendingFiner{true}
    , m_pendingFormants{false}
{ }

RubberBandDsp::~RubberBandDsp() = default;

QString RubberBandDsp::staticId()
{
    return QStringLiteral("fooyin.dsp.rubberband");
}

QString RubberBandDsp::name() const
{
    const double tempo = m_pendingTempo.load();
    const double pitch = m_pendingPitch.load();

    QStringList parts;
    if(std::abs(tempo - 1.0) >= 0.0001) {
        parts.append(QStringLiteral("%1%").arg(QString::number(tempo * 100.0, 'f', 1)));
    }
    if(std::abs(pitch) >= 0.0001) {
        parts.append(QStringLiteral("%1 st").arg(QString::number(pitch, 'f', 2)));
    }

    const QString base = QStringLiteral("Rubber Band Tempo/Pitch");
    return parts.empty() ? base : QStringLiteral("%1 (%2)").arg(base, parts.join(QStringLiteral(", ")));
}

QString RubberBandDsp::id() const
{
    return staticId();
}

bool RubberBandDsp::supportsLiveSettings() const
{
    return true;
}

AudioFormat RubberBandDsp::outputFormat(const AudioFormat& input) const
{
    return input;
}

void RubberBandDsp::prepare(const AudioFormat& format)
{
    m_format = format;
    applyPendingSettings();
    recreateStretcher();
}

void RubberBandDsp::process(ProcessingBufferList& chunks)
{
    if(!m_format.isValid()) {
        chunks.clear();
        return;
    }

    applyPendingSettings();

    ProcessingBufferList output;
    const size_t count = chunks.count();
    for(size_t i{0}; i < count; ++i) {
        const auto* buffer = chunks.item(i);
        if(buffer && buffer->isValid() && buffer->frameCount() > 0) {
            processBuffer(*buffer, output);
        }
    }

    chunks.clear();
    const size_t outCount = output.count();
    for(size_t i{0}; i < outCount; ++i) {
        if(const auto* buffer = output.item(i); buffer && buffer->isValid()) {
            chunks.addChunk(*buffer);
        }
    }
}

void RubberBandDsp::reset()
{
    if(m_stretcher) {
        m_stretcher->reset();
        m_discardFrames = m_stretcher->getStartDelay();
    }
    resetTiming();
}

void RubberBandDsp::flush(ProcessingBufferList& chunks, FlushMode mode)
{
    if(!m_stretcher || m_bypass) {
        resetTiming();
        return;
    }

    if(mode == FlushMode::Flush) {
        reset();
        return;
    }

    // End of track: push the final (empty) block and collect the tail
    if(!m_hasOutputCursor) {
        m_hasOutputCursor = true;
    }
    m_stretcher->process(m_inPtrs.data(), 0, true);
    drain(chunks);
    reset();
}

int RubberBandDsp::latencyFrames() const
{
    // The start delay is discarded from the output, so no extra latency is reported
    return 0;
}

QByteArray RubberBandDsp::saveSettings() const
{
    RubberBandSettings settings;
    settings.tempo            = m_pendingTempo.load();
    settings.pitchSemitones   = m_pendingPitch.load();
    settings.finerEngine      = m_pendingFiner.load();
    settings.preserveFormants = m_pendingFormants.load();
    return settings.save();
}

bool RubberBandDsp::loadSettings(const QByteArray& preset)
{
    RubberBandSettings settings;
    if(!settings.load(preset)) {
        return false;
    }
    m_pendingTempo.store(settings.tempo);
    m_pendingPitch.store(settings.pitchSemitones);
    m_pendingFiner.store(settings.finerEngine);
    m_pendingFormants.store(settings.preserveFormants);
    return true;
}

void RubberBandDsp::recreateStretcher()
{
    m_stretcher.reset();
    resetTiming();

    if(!m_format.isValid() || m_format.sampleRate() > MaxSampleRate) {
        m_bypass = true;
        return;
    }

    m_bypass = m_active.isNeutral();
    if(m_bypass) {
        return;
    }

    const int channels = std::max(1, m_format.channelCount());

    RubberBandStretcher::Options options = RubberBandStretcher::OptionProcessRealTime
                                         | RubberBandStretcher::OptionPitchHighConsistency
                                         | RubberBandStretcher::OptionChannelsTogether;
    options |= m_active.finerEngine ? RubberBandStretcher::OptionEngineFiner : RubberBandStretcher::OptionEngineFaster;
    options |= m_active.preserveFormants ? RubberBandStretcher::OptionFormantPreserved
                                         : RubberBandStretcher::OptionFormantShifted;

    m_stretcher = std::make_unique<RubberBandStretcher>(static_cast<size_t>(m_format.sampleRate()),
                                                        static_cast<size_t>(channels), options,
                                                        1.0 / m_active.tempo, pitchScale(m_active.pitchSemitones));
    m_stretcher->setMaxProcessSize(MaxBlockFrames);
    m_discardFrames = m_stretcher->getStartDelay();

    m_planarIn.assign(static_cast<size_t>(channels), std::vector<float>(MaxBlockFrames));
    m_planarOut.assign(static_cast<size_t>(channels), {});
    m_inPtrs.resize(static_cast<size_t>(channels));
    m_outPtrs.resize(static_cast<size_t>(channels));
    for(int c{0}; c < channels; ++c) {
        m_inPtrs[static_cast<size_t>(c)] = m_planarIn[static_cast<size_t>(c)].data();
    }
}

void RubberBandDsp::applyPendingSettings()
{
    RubberBandSettings next;
    next.tempo            = m_pendingTempo.load();
    next.pitchSemitones   = m_pendingPitch.load();
    next.finerEngine      = m_pendingFiner.load();
    next.preserveFormants = m_pendingFormants.load();

    const bool engineChanged
        = next.finerEngine != m_active.finerEngine || next.preserveFormants != m_active.preserveFormants;
    const bool bypassChanged = next.isNeutral() != m_bypass;
    const bool ratioChanged  = std::abs(next.tempo - m_active.tempo) > 0.000001
                           || std::abs(next.pitchSemitones - m_active.pitchSemitones) > 0.000001;

    if(!engineChanged && !bypassChanged && !ratioChanged) {
        return;
    }

    m_active = next;

    if(engineChanged || bypassChanged || !m_stretcher) {
        recreateStretcher();
        return;
    }

    // Realtime mode allows ratio changes between process() calls
    m_stretcher->setTimeRatio(1.0 / m_active.tempo);
    m_stretcher->setPitchScale(pitchScale(m_active.pitchSemitones));
}

void RubberBandDsp::resetTiming()
{
    m_hasOutputCursor    = false;
    m_outputCursorNs     = 0;
    m_outputCursorFracNs = 0.0;
    m_inputSourceFrameNs = 0.0;
}

void RubberBandDsp::processBuffer(const ProcessingBuffer& buffer, ProcessingBufferList& output)
{
    const AudioFormat format{buffer.format()};
    if(!format.isValid()) {
        return;
    }

    if(format.sampleRate() != m_format.sampleRate() || format.channelCount() != m_format.channelCount()) {
        m_format = format;
        recreateStretcher();
    }

    if(m_bypass || !m_stretcher) {
        output.addChunk(buffer);
        return;
    }

    const int channels   = std::max(1, m_format.channelCount());
    const int frames     = buffer.frameCount();
    const auto input     = buffer.constData();
    const size_t samples = static_cast<size_t>(frames) * static_cast<size_t>(channels);
    if(frames <= 0 || input.size() < samples) {
        return;
    }

    if(!m_hasOutputCursor) {
        m_outputCursorNs     = buffer.startTimeNs();
        m_hasOutputCursor    = true;
        m_outputCursorFracNs = 0.0;
    }

    const double nominalFrameNs = static_cast<double>(Time::NsPerSecond) / std::max(1, m_format.sampleRate());
    const double sourceFrameNs  = buffer.sourceFrameDurationNs() > 0
                                    ? static_cast<double>(buffer.sourceFrameDurationNs())
                                    : nominalFrameNs;
    m_inputSourceFrameNs
        = m_inputSourceFrameNs <= 0.0 ? sourceFrameNs : (m_inputSourceFrameNs * 0.85) + (sourceFrameNs * 0.15);

    // Feed interleaved input to the stretcher as planar blocks
    size_t offset{0};
    while(offset < static_cast<size_t>(frames)) {
        const size_t block = std::min(MaxBlockFrames, static_cast<size_t>(frames) - offset);
        for(size_t f{0}; f < block; ++f) {
            const size_t base = (offset + f) * static_cast<size_t>(channels);
            for(int c{0}; c < channels; ++c) {
                m_planarIn[static_cast<size_t>(c)][f] = static_cast<float>(input[base + static_cast<size_t>(c)]);
            }
        }
        m_stretcher->process(m_inPtrs.data(), block, false);
        drain(output);
        offset += block;
    }
}

void RubberBandDsp::drain(ProcessingBufferList& output)
{
    const int channels = std::max(1, m_format.channelCount());

    while(true) {
        const int available = m_stretcher->available();
        if(available <= 0) {
            break;
        }

        const auto frames = static_cast<size_t>(available);
        for(int c{0}; c < channels; ++c) {
            auto& plane = m_planarOut[static_cast<size_t>(c)];
            plane.resize(frames);
            m_outPtrs[static_cast<size_t>(c)] = plane.data();
        }

        size_t received = m_stretcher->retrieve(m_outPtrs.data(), frames);
        if(received == 0) {
            break;
        }

        // Drop the stretcher's start delay so output stays aligned with the input
        size_t skip = std::min(m_discardFrames, received);
        m_discardFrames -= skip;
        received -= skip;
        if(received == 0) {
            continue;
        }

        const size_t outSamples = received * static_cast<size_t>(channels);
        auto* outBuffer         = output.addItem(m_format, m_outputCursorNs, outSamples);
        if(!outBuffer) {
            break;
        }

        auto outData = outBuffer->data();
        if(outData.size() < outSamples) {
            output.removeByIdx(output.count() - 1);
            break;
        }

        for(size_t f{0}; f < received; ++f) {
            for(int c{0}; c < channels; ++c) {
                outData[(f * static_cast<size_t>(channels)) + static_cast<size_t>(c)]
                    = static_cast<double>(m_planarOut[static_cast<size_t>(c)][skip + f]);
            }
        }

        // Each output frame covers `tempo` source frames of the original track
        const double nominalFrameNs = static_cast<double>(Time::NsPerSecond) / std::max(1, m_format.sampleRate());
        const double baseFrameNs    = m_inputSourceFrameNs > 0.0 ? m_inputSourceFrameNs : nominalFrameNs;
        const double mappedFrameNs  = std::max(1.0, baseFrameNs * std::max(MinRateScale, m_active.tempo));
        outBuffer->setSourceFrameDurationNs(static_cast<uint64_t>(std::max<int64_t>(1, std::llround(mappedFrameNs))));

        const double advance = (static_cast<double>(received) * mappedFrameNs) + m_outputCursorFracNs;
        const auto advanceNs = static_cast<uint64_t>(std::max(0.0, std::floor(advance)));
        m_outputCursorFracNs = advance - static_cast<double>(advanceNs);
        m_outputCursorNs += advanceNs;
    }
}
} // namespace Fooyin::RubberBand
