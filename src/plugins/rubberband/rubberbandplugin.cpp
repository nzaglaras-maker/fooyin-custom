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

#include "rubberbandplugin.h"

#include "rubberbanddsp.h"
#include "rubberbandsettingswidget.h"

namespace Fooyin::RubberBand {
std::vector<DspNode::Entry> RubberBandPlugin::dspCreators() const
{
    const RubberBandDsp dsp;
    return {{.id = dsp.id(), .name = QStringLiteral("Rubber Band Tempo/Pitch"),
             .factory = []() { return std::make_unique<RubberBandDsp>(); }}};
}

std::vector<std::unique_ptr<DspSettingsProvider>> RubberBandPlugin::settingsProviders() const
{
    std::vector<std::unique_ptr<DspSettingsProvider>> providers;
    providers.push_back(std::make_unique<RubberBandSettingsProvider>());
    return providers;
}
} // namespace Fooyin::RubberBand
