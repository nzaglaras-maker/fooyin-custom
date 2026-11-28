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

#include "middleclickautoscroll.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>

#include <cmath>

namespace Fooyin {
namespace {
constexpr int DeadZonePx      = 10;
constexpr int MarkerSize      = 32;
constexpr int FrameIntervalMs = 8;
//! A press shorter than this without moving starts "click" mode instead of "hold" mode
constexpr int HoldThresholdMs = 350;

//! Pixels per second for a cursor @p distance px past the dead zone
double speedForDistance(double distance)
{
    return (6.0 * distance) + (0.06 * distance * distance);
}

class AutoScrollMarker : public QWidget
{
public:
    AutoScrollMarker(bool vertical, bool horizontal)
        : QWidget{nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                               | Qt::WindowDoesNotAcceptFocus}
        , m_vertical{vertical}
        , m_horizontal{horizontal}
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedSize(MarkerSize, MarkerSize);
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override
    {
        QPainter painter{this};
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF circle = QRectF{rect()}.adjusted(1.5, 1.5, -1.5, -1.5);
        painter.setPen(QPen{QColor{0, 0, 0, 170}, 1.0});
        painter.setBrush(QColor{255, 255, 255, 225});
        painter.drawEllipse(circle);

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor{0, 0, 0, 200});
        const QPointF c = circle.center();

        const auto arrow = [&painter](QPointF tip, QPointF left, QPointF right) {
            QPainterPath path;
            path.moveTo(tip);
            path.lineTo(left);
            path.lineTo(right);
            path.closeSubpath();
            painter.drawPath(path);
        };

        constexpr double Reach = 10.0;
        constexpr double Half  = 4.0;
        constexpr double Depth = 4.5;
        // Always the four-way cross, like Windows/foobar2000; arrows for a direction that can't scroll are faded
        painter.setBrush(QColor{0, 0, 0, m_vertical ? 200 : 70});
        {
            arrow({c.x(), c.y() - Reach}, {c.x() - Half, c.y() - Reach + Depth}, {c.x() + Half, c.y() - Reach + Depth});
            arrow({c.x(), c.y() + Reach}, {c.x() - Half, c.y() + Reach - Depth}, {c.x() + Half, c.y() + Reach - Depth});
        }
        painter.setBrush(QColor{0, 0, 0, m_horizontal ? 200 : 70});
        {
            arrow({c.x() - Reach, c.y()}, {c.x() - Reach + Depth, c.y() - Half}, {c.x() - Reach + Depth, c.y() + Half});
            arrow({c.x() + Reach, c.y()}, {c.x() + Reach - Depth, c.y() - Half}, {c.x() + Reach - Depth, c.y() + Half});
        }
        painter.setBrush(QColor{0, 0, 0, 200});
        painter.drawEllipse(c, 1.8, 1.8);
    }

private:
    bool m_vertical;
    bool m_horizontal;
};

bool canScroll(const QScrollBar* bar)
{
    return bar && bar->isEnabled() && bar->maximum() > bar->minimum();
}

bool inUse(const QObject* object)
{
    return object && object->property(MiddleClickAutoScroll::MiddleClickInUseProperty).toBool();
}
} // namespace

MiddleClickAutoScroll::MiddleClickAutoScroll(QObject* parent)
    : QObject{parent}
{
    qApp->installEventFilter(this);
}

MiddleClickAutoScroll::~MiddleClickAutoScroll()
{
    stop();
}

QAbstractItemView* MiddleClickAutoScroll::viewForViewport(QObject* object) const
{
    // The click may land on a child of the viewport (editors, overlays...), so walk up to the view
    auto* widget = qobject_cast<QWidget*>(object);
    while(widget && !widget->isWindow()) {
        auto* parent = widget->parentWidget();
        if(auto* view = qobject_cast<QAbstractItemView*>(parent); view && view->viewport() == widget) {
            return view;
        }
        if(qobject_cast<QAbstractItemView*>(widget)) {
            // Scrollbars and headers belong to the view but aren't its content
            return nullptr;
        }
        widget = parent;
    }
    return nullptr;
}

bool MiddleClickAutoScroll::eventFilter(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();

    if(m_view) {
        switch(type) {
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonDblClick: {
                // Any click ends click-mode scrolling and is swallowed, like Windows autoscroll
                if(!m_holding) {
                    stop();
                    return true;
                }
                return true;
            }
            case QEvent::MouseButtonRelease: {
                const auto* mouse = static_cast<QMouseEvent*>(event);
                if(mouse->button() == Qt::MiddleButton && m_holding) {
                    const bool quickClick = !m_moved && m_pressClock.elapsed() < HoldThresholdMs;
                    if(quickClick) {
                        // Released straight away: keep scrolling until the next click
                        m_holding = false;
                    }
                    else {
                        stop();
                    }
                }
                return true;
            }
            case QEvent::MouseMove: {
                const QPoint delta = QCursor::pos() - m_origin;
                if(std::abs(delta.x()) > DeadZonePx || std::abs(delta.y()) > DeadZonePx) {
                    m_moved = true;
                }
                return false;
            }
            case QEvent::Wheel:
            case QEvent::KeyPress:
            case QEvent::ShortcutOverride:
                stop();
                return type != QEvent::Wheel;
            case QEvent::ApplicationDeactivate:
            case QEvent::WindowDeactivate:
                stop();
                return false;
            default:
                return false;
        }
    }

    if(type != QEvent::MouseButtonPress) {
        return false;
    }

    const auto* mouse = static_cast<QMouseEvent*>(event);
    if(mouse->button() != Qt::MiddleButton || mouse->modifiers() != Qt::NoModifier) {
        return false;
    }

    QAbstractItemView* view = viewForViewport(watched);
    if(!view || inUse(view) || inUse(watched)) {
        return false;
    }

    if(!canScroll(view->verticalScrollBar()) && !canScroll(view->horizontalScrollBar())) {
        return false;
    }

    start(view, mouse->globalPosition().toPoint());
    return true;
}

void MiddleClickAutoScroll::timerEvent(QTimerEvent* event)
{
    if(event->timerId() == m_timer.timerId()) {
        scrollStep();
        return;
    }
    QObject::timerEvent(event);
}

void MiddleClickAutoScroll::start(QAbstractItemView* view, const QPoint& globalPos)
{
    stop();

    m_view                  = view;
    m_origin                = globalPos;
    m_holding               = true;
    m_moved                 = false;
    m_pendingX              = 0.0;
    m_pendingY              = 0.0;
    m_canScrollVertically   = canScroll(view->verticalScrollBar());
    m_canScrollHorizontally = canScroll(view->horizontalScrollBar());

    auto* marker = new AutoScrollMarker(m_canScrollVertically, m_canScrollHorizontally);
    marker->move(globalPos - QPoint{MarkerSize / 2, MarkerSize / 2});
    marker->show();
    m_marker = marker;

    QApplication::setOverrideCursor(Qt::SizeAllCursor);

    m_pressClock.start();
    m_frameClock.start();
    m_timer.start(FrameIntervalMs, Qt::PreciseTimer, this);
}

void MiddleClickAutoScroll::stop()
{
    if(!m_timer.isActive() && !m_marker) {
        m_view = nullptr;
        return;
    }

    m_timer.stop();
    if(m_marker) {
        m_marker->deleteLater();
    }
    m_marker = nullptr;
    m_view   = nullptr;
    QApplication::restoreOverrideCursor();
}

void MiddleClickAutoScroll::scrollStep()
{
    if(!m_view || !m_view->isVisible()) {
        stop();
        return;
    }

    const double seconds = static_cast<double>(m_frameClock.nsecsElapsed()) / 1e9;
    m_frameClock.restart();

    const QPoint delta  = QCursor::pos() - m_origin;
    const auto velocity = [](int offset) {
        const int distance = std::abs(offset) - DeadZonePx;
        if(distance <= 0) {
            return 0.0;
        }
        return std::copysign(speedForDistance(distance), static_cast<double>(offset));
    };

    if(m_canScrollVertically) {
        scrollBy(true, velocity(delta.y()) * seconds);
    }
    if(m_canScrollHorizontally) {
        scrollBy(false, velocity(delta.x()) * seconds);
    }
}

void MiddleClickAutoScroll::scrollBy(bool vertical, double pixels)
{
    QScrollBar* bar = vertical ? m_view->verticalScrollBar() : m_view->horizontalScrollBar();
    if(!bar) {
        return;
    }

    // Item-based scrolling counts rows, not pixels: convert using the row height
    double unitsPerPixel{1.0};
    const auto mode = vertical ? m_view->verticalScrollMode() : m_view->horizontalScrollMode();
    if(mode == QAbstractItemView::ScrollPerItem) {
        const int itemSize = vertical ? m_view->sizeHintForRow(0) : m_view->sizeHintForColumn(0);
        unitsPerPixel      = 1.0 / std::max(1, itemSize);
    }

    double& pending = vertical ? m_pendingY : m_pendingX;
    pending += pixels * unitsPerPixel;

    const auto step = static_cast<int>(pending);
    if(step == 0) {
        return;
    }
    pending -= step;

    const int before = bar->value();
    bar->setValue(before + step);
    if(bar->value() == before) {
        pending = 0.0;
    }
}
} // namespace Fooyin

#include "gui/widgets/moc_middleclickautoscroll.cpp"
