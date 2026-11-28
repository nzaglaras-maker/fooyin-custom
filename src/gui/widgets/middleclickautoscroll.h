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

#include <QBasicTimer>
#include <QElapsedTimer>
#include <QObject>
#include <QPoint>
#include <QPointer>

class QAbstractItemView;
class QWidget;

namespace Fooyin {
/*!
 * Windows/foobar2000-style middle-button autoscroll for item views (playlists, trees, lists).
 *
 * Middle-click a scrollable view and move the mouse away from the marker to scroll; speed grows with distance.
 * A quick click keeps scrolling until the next click or key press; holding the button scrolls until release.
 * Views that use middle-click for something else set the dynamic property @c MiddleClickInUseProperty.
 */
class MiddleClickAutoScroll : public QObject
{
    Q_OBJECT

public:
    //! Dynamic bool property on a view (or its viewport) that opts it out of autoscroll
    static constexpr auto MiddleClickInUseProperty = "fyMiddleClickInUse";

    explicit MiddleClickAutoScroll(QObject* parent = nullptr);
    ~MiddleClickAutoScroll() override;

    bool eventFilter(QObject* watched, QEvent* event) override;

protected:
    void timerEvent(QTimerEvent* event) override;

private:
    [[nodiscard]] QAbstractItemView* viewForViewport(QObject* object) const;
    void start(QAbstractItemView* view, const QPoint& globalPos);
    void stop();
    void scrollStep();
    void scrollBy(bool vertical, double pixels);

    QPointer<QAbstractItemView> m_view;
    QPointer<QWidget> m_marker;
    QPoint m_origin;
    QBasicTimer m_timer;
    QElapsedTimer m_frameClock;
    QElapsedTimer m_pressClock;
    bool m_holding{false};
    bool m_moved{false};
    bool m_canScrollVertically{false};
    bool m_canScrollHorizontally{false};
    double m_pendingX{0.0};
    double m_pendingY{0.0};
};
} // namespace Fooyin
