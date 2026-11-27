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

#include "consolewidget.h"

#include "logging/logwidget.h"

#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace Fooyin {
ConsoleWidget::ConsoleWidget(SettingsManager* settings, QWidget* parent)
    : FyWidget{parent}
    , m_log{new LogWidget(settings, this)}
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_log);
}

QString ConsoleWidget::name() const
{
    return tr("Console");
}

QString ConsoleWidget::layoutName() const
{
    return u"Console"_s;
}
} // namespace Fooyin
