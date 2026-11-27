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

#include <QString>

#include <atomic>
#include <optional>

namespace Fooyin {
class AudioLoader;
class Track;

namespace KeyBpm {
//! Tags written to fooyin's database (never to files)
constexpr auto BpmTag     = "BPM";
constexpr auto KeyTag     = "INITIALKEY";
constexpr auto CamelotTag = "CAMELOT";
constexpr auto KeyNameTag = "KEYNAME";

//! A musical key, convertible to Camelot notation like Mixed In Key
struct MusicalKey
{
    int pitchClass{-1}; //!< 0 = C ... 11 = B
    bool minor{false};

    [[nodiscard]] bool isValid() const;
    //! e.g. "8A"
    [[nodiscard]] QString camelot() const;
    //! e.g. "Am", "F#"
    [[nodiscard]] QString shortName() const;
    //! e.g. "A minor", "F# major"
    [[nodiscard]] QString longName() const;

    //! Parses existing key tags such as "8A", "08A", "Am", "A minor", "G#m", "Ebmaj"
    [[nodiscard]] static MusicalKey fromText(const QString& text);
};

struct AnalysisResult
{
    double bpm{0.0}; //!< 0 if no tempo could be found
    MusicalKey key;  //!< invalid if no key could be found
};

//! Decodes (up to the first MaxAnalysisSeconds of) @p track and detects its tempo and key.
//! Runs synchronously; call from a worker thread. Returns nothing if the track can't be decoded or @p cancel is set.
std::optional<AnalysisResult> analyseTrack(const AudioLoader& loader, const Track& track,
                                           const std::atomic<bool>& cancel);

//! Doubles or halves @p bpm into the range [75, 175), e.g. 69 -> 138, 180 -> 90, 174 stays 174
double foldBpm(double bpm);
} // namespace KeyBpm
} // namespace Fooyin
