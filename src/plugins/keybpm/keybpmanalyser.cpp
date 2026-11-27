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

#include "keybpmanalyser.h"

#include <core/engine/audioconverter.h>
#include <core/engine/audioloader.h>
#include <core/track.h>

#include <aubio/aubio.h>
#include <keyfinder/keyfinder.h>

#include <QLoggingCategory>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

Q_LOGGING_CATEGORY(KEYBPM, "fy.keybpm")

using namespace Qt::StringLiterals;

namespace Fooyin::KeyBpm {
namespace {
//! Long DJ mixes are only analysed from the start; enough for a stable tempo and key
constexpr int MaxAnalysisSeconds = 600;
constexpr int DecodeFrames       = 16384;
constexpr uint_t TempoWindow     = 1024;
constexpr uint_t TempoHop        = 512;
//! Beats needed before a tempo is trusted
constexpr size_t MinBeats = 16;

// Sharps read better for these minor keys (C#m, G#m), flats for the rest, as DJ software shows them
constexpr std::array<const char*, 12> MajorNames{"C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
constexpr std::array<const char*, 12> MinorNames{"C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B"};

int positiveMod(int value, int mod)
{
    return ((value % mod) + mod) % mod;
}

MusicalKey fromKeyFinder(KeyFinder::key_t key)
{
    if(key == KeyFinder::SILENCE) {
        return {};
    }
    // libkeyfinder orders keys A major, A minor, Bb major, Bb minor, ... Ab major, Ab minor
    const auto index = static_cast<int>(key);
    return {.pitchClass = (9 + (index / 2)) % 12, .minor = (index % 2) == 1};
}

struct AubioTempoDeleter
{
    void operator()(aubio_tempo_t* tempo) const
    {
        del_aubio_tempo(tempo);
    }
};

struct FvecDeleter
{
    void operator()(fvec_t* vec) const
    {
        del_fvec(vec);
    }
};
} // namespace

bool MusicalKey::isValid() const
{
    return pitchClass >= 0 && pitchClass < 12;
}

QString MusicalKey::camelot() const
{
    if(!isValid()) {
        return {};
    }
    // Moving a fifth up is one step round the wheel; A minor is 8A and C major is 8B
    const int number = minor ? positiveMod((pitchClass - 8) * 7, 12) + 1 : positiveMod((pitchClass - 11) * 7, 12) + 1;
    return QString::number(number) + (minor ? u"A"_s : u"B"_s);
}

QString MusicalKey::shortName() const
{
    if(!isValid()) {
        return {};
    }
    return minor ? QString::fromLatin1(MinorNames.at(pitchClass)) + u"m"_s
                 : QString::fromLatin1(MajorNames.at(pitchClass));
}

QString MusicalKey::longName() const
{
    if(!isValid()) {
        return {};
    }
    return minor ? QString::fromLatin1(MinorNames.at(pitchClass)) + u" minor"_s
                 : QString::fromLatin1(MajorNames.at(pitchClass)) + u" major"_s;
}

MusicalKey MusicalKey::fromText(const QString& text)
{
    const QString value = text.trimmed();
    if(value.isEmpty()) {
        return {};
    }

    // Camelot: 1A-12A (minor), 1B-12B (major)
    static const QRegularExpression camelotRe{uR"(^0?(1[0-2]|[1-9])\s*([ABab])$)"_s};
    if(const auto match = camelotRe.match(value); match.hasMatch()) {
        const int number = match.captured(1).toInt();
        const bool minor = match.captured(2).compare(u"A"_s, Qt::CaseInsensitive) == 0;
        for(int pc{0}; pc < 12; ++pc) {
            const MusicalKey key{.pitchClass = pc, .minor = minor};
            if(key.camelot() == QString::number(number) + (minor ? u"A"_s : u"B"_s)) {
                return key;
            }
        }
        return {};
    }

    // Note name with optional accidental and mode: Am, A minor, Amin, G#m, Ebmaj, F#, Bb major, "o" = off key
    static const QRegularExpression nameRe{uR"(^([A-Ga-g])\s*([#♯b♭]?)\s*(m|min|minor|maj|major|M)?$)"_s};
    const auto match = nameRe.match(value);
    if(!match.hasMatch()) {
        return {};
    }

    static constexpr std::array<int, 7> NaturalPitch{9, 11, 0, 2, 4, 5, 7}; // A B C D E F G
    int pitch = NaturalPitch.at(match.captured(1).toUpper().at(0).unicode() - u'A');

    const QString accidental = match.captured(2);
    if(accidental == u"#"_s || accidental == u"♯"_s) {
        ++pitch;
    }
    else if(accidental == u"b"_s || accidental == u"♭"_s) {
        --pitch;
    }

    const QString mode = match.captured(3);
    const bool minor   = mode == u"m"_s || mode.startsWith(u"min"_s, Qt::CaseInsensitive);
    return {.pitchClass = positiveMod(pitch, 12), .minor = minor};
}

double foldBpm(double bpm)
{
    if(!(bpm > 0.0) || !std::isfinite(bpm)) {
        return 0.0;
    }
    while(bpm < 75.0) {
        bpm *= 2.0;
    }
    while(bpm >= 175.0) {
        bpm /= 2.0;
    }
    return bpm;
}

std::optional<AnalysisResult> analyseTrack(const AudioLoader& loader, const Track& track,
                                           const std::atomic<bool>& cancel)
{
    const auto loaded
        = loader.loadDecoderForTrack(track, AudioDecoder::NoSeeking | AudioDecoder::NoInfiniteLooping);
    if(!loaded.decoder || !loaded.format) {
        qCWarning(KEYBPM) << "No decoder available for" << track.filepath();
        return {};
    }

    AudioDecoder* decoder = loaded.decoder.get();
    AudioFormat format    = loaded.format.value();
    const int sampleRate  = format.sampleRate();
    const int channels    = format.channelCount();
    if(sampleRate <= 0 || channels <= 0) {
        return {};
    }
    format.setSampleFormat(SampleFormat::F32);

    std::unique_ptr<aubio_tempo_t, AubioTempoDeleter> tempo{
        new_aubio_tempo("default", TempoWindow, TempoHop, static_cast<uint_t>(sampleRate))};
    std::unique_ptr<fvec_t, FvecDeleter> tempoIn{new_fvec(TempoHop)};
    std::unique_ptr<fvec_t, FvecDeleter> tempoOut{new_fvec(1)};
    if(!tempo || !tempoIn || !tempoOut) {
        return {};
    }

    KeyFinder::KeyFinder keyFinder;
    KeyFinder::Workspace workspace;

    std::vector<float> mono;
    std::vector<double> beatTimes;
    uint_t hopFill{0};
    uint64_t framesRead{0};
    const auto maxFrames = static_cast<uint64_t>(sampleRate) * MaxAnalysisSeconds;

    decoder->start();

    AudioBuffer buffer;
    while(framesRead < maxFrames && (buffer = decoder->readBuffer(DecodeFrames)).isValid()) {
        if(cancel.load(std::memory_order_relaxed)) {
            return {};
        }

        buffer = Audio::convert(buffer, format);
        if(!buffer.isValid()) {
            break;
        }

        const int frames     = buffer.frameCount();
        const auto* samples  = reinterpret_cast<const float*>(buffer.constData().data());
        const float scale    = 1.0F / static_cast<float>(channels);
        mono.resize(static_cast<size_t>(frames));
        for(int frame{0}; frame < frames; ++frame) {
            float sum{0.0F};
            for(int ch{0}; ch < channels; ++ch) {
                sum += samples[(static_cast<size_t>(frame) * channels) + ch];
            }
            mono[static_cast<size_t>(frame)] = sum * scale;
        }
        framesRead += static_cast<uint64_t>(frames);

        // Key: libkeyfinder takes audio a chunk at a time
        KeyFinder::AudioData chunk;
        chunk.setFrameRate(static_cast<unsigned int>(sampleRate));
        chunk.setChannels(1);
        chunk.addToSampleCount(static_cast<unsigned int>(frames));
        for(int frame{0}; frame < frames; ++frame) {
            chunk.setSample(static_cast<unsigned int>(frame), mono[static_cast<size_t>(frame)]);
        }
        keyFinder.progressiveChromagram(std::move(chunk), workspace);

        // Tempo: aubio takes fixed hops and reports each beat it finds
        for(const float sample : mono) {
            tempoIn->data[hopFill++] = sample;
            if(hopFill == TempoHop) {
                hopFill = 0;
                aubio_tempo_do(tempo.get(), tempoIn.get(), tempoOut.get());
                if(tempoOut->data[0] != 0.0F) {
                    beatTimes.push_back(aubio_tempo_get_last_s(tempo.get()));
                }
            }
        }
    }

    if(cancel.load(std::memory_order_relaxed) || framesRead == 0) {
        return {};
    }

    AnalysisResult result;

    keyFinder.finalChromagram(workspace);
    result.key = fromKeyFinder(keyFinder.keyOfChromagram(workspace));

    // Median beat interval is robust to the odd missed or doubled beat
    if(beatTimes.size() >= MinBeats) {
        std::vector<double> intervals;
        intervals.reserve(beatTimes.size());
        for(size_t i{1}; i < beatTimes.size(); ++i) {
            const double interval = beatTimes[i] - beatTimes[i - 1];
            if(interval > 0.2 && interval < 2.0) {
                intervals.push_back(interval);
            }
        }
        if(intervals.size() >= MinBeats / 2) {
            const auto middle = intervals.begin() + static_cast<std::ptrdiff_t>(intervals.size() / 2);
            std::ranges::nth_element(intervals, middle);
            result.bpm = foldBpm(60.0 / *middle);
        }
    }
    if(result.bpm <= 0.0) {
        result.bpm = foldBpm(aubio_tempo_get_bpm(tempo.get()));
    }

    qCInfo(KEYBPM) << "Analysed" << track.filepath() << "bpm" << result.bpm << "key" << result.key.camelot()
                   << result.key.longName();
    return result;
}
} // namespace Fooyin::KeyBpm
