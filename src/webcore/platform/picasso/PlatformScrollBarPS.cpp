/*
** PlatformScrollBarPS.cpp: PlatformScrollBar implements by picasso.
**
** Copyright(C) 2009 Zhang Ji Peng (onecoolx@gmail.com)
**
*/

#include "config.h"
#include "PlatformScrollBar.h"
#include "EventHandler.h"
#include "FrameView.h"
#include "Frame.h"
#include "Settings.h"
#include "AffineTransform.h"
#include "GraphicsContext.h"
#include "Path.h"
#include "PlatformMouseEvent.h"
#include "Debug.h"

namespace WebCore {
using namespace std;

static int scrollbarThickness()
{
    int width = Settings::globalSettings()->scrollBarWidth();
    return width > 0 ? width : 0;
}

static Color scrollbarThumbColor(bool hovered, bool pressed)
{
    // 和 Chrome 的 Fluent 滚动条一样用半透明深色滑块：浅色页面呈中灰，
    // 深色页面也能自然融入，不再有 2008 版的青色高光渐变。
    if (pressed)
        return Color(0, 0, 0, 0x99);
    if (hovered)
        return Color(0, 0, 0, 0x78);
    return Color(0, 0, 0, 0x5A);
}

const double cInitialTimerDelay = 0.25;
const double cNormalTimerDelay = 0.05;

Color PlatformScrollbar::g_cornerColor(241, 241, 241);

PlatformScrollbar::PlatformScrollbar(ScrollbarClient* client, ScrollbarOrientation orientation, ScrollbarControlSize size)
    : Scrollbar(client, orientation, size), m_hoveredPart(NoPart), m_pressedPart(NoPart), m_pressedPos(0),
      m_scrollTimer(this, &PlatformScrollbar::autoscrollTimerFired),
      m_overlapsResizer(false)
{
    int thickness = scrollbarThickness();
    if (orientation == VerticalScrollbar)
        setFrameGeometry(IntRect(0, 0, thickness, thickness));
    else
        setFrameGeometry(IntRect(0, 0, thickness, thickness));
}

PlatformScrollbar::~PlatformScrollbar()
{
    stopTimerIfNeeded();
}

void PlatformScrollbar::updateThumbPosition()
{
    invalidateTrack();
}

void PlatformScrollbar::updateThumbProportion()
{
    invalidateTrack();
}

void PlatformScrollbar::invalidateTrack()
{
    // 轨道和两端的箭头按钮共用整条滚动条底色。
    IntRect rect(x(), y(), width(), height());
    rect.move(-x(), -y());
    invalidateRect(rect);
}

void PlatformScrollbar::invalidatePart(ScrollbarPart part)
{
    if (part == NoPart)
        return;

    IntRect result;
    switch (part) {
        case BackButtonPart:
            result = backButtonRect();
            break;
        case ForwardButtonPart:
            result = forwardButtonRect();
            break;
        default: {
            IntRect beforeThumbRect, thumbRect, afterThumbRect;
            splitTrack(trackRect(), beforeThumbRect, thumbRect, afterThumbRect);
            if (part == BackTrackPart)
                result = beforeThumbRect;
            else if (part == ForwardTrackPart)
                result = afterThumbRect;
            else
                result = thumbRect;
        }
    }
    result.move(-x(), -y());
    invalidateRect(result);
}

int PlatformScrollbar::width() const
{
    return Widget::width();
}

int PlatformScrollbar::height() const
{
    return Widget::height();
}

void PlatformScrollbar::setRect(const IntRect& rect)
{
    // Get our window resizer rect and see if we overlap.  Adjust to avoid the overlap
    // if necessary.
    IntRect adjustedRect(rect);
    if (parent() && parent()->isFrameView()) {
        bool overlapsResizer = false;
        FrameView* view = static_cast<FrameView*>(parent());
        IntRect resizerRect = view->windowResizerRect();
        resizerRect.setLocation(view->convertFromContainingWindow(resizerRect.location()));
        if (rect.intersects(resizerRect)) {
            if (orientation() == HorizontalScrollbar) {
                int overlap = rect.right() - resizerRect.x();
                if (overlap > 0 && resizerRect.right() >= rect.right()) {
                    adjustedRect.setWidth(rect.width() - overlap);
                    overlapsResizer = true;
                }
            } else {
                int overlap = rect.bottom() - resizerRect.y();
                if (overlap > 0 && resizerRect.bottom() >= rect.bottom()) {
                    adjustedRect.setHeight(rect.height() - overlap);
                    overlapsResizer = true;
                }
            }
        }

        if (overlapsResizer != m_overlapsResizer) {
            m_overlapsResizer = overlapsResizer;
            view->adjustOverlappingScrollbarCount(m_overlapsResizer ? 1 : -1);
        }
    }

    setFrameGeometry(adjustedRect);
}

void PlatformScrollbar::setParent(ScrollView* parentView)
{
    if (!parentView && m_overlapsResizer && parent() && parent()->isFrameView())
        static_cast<FrameView*>(parent())->adjustOverlappingScrollbarCount(-1);
    Widget::setParent(parentView);
}

void PlatformScrollbar::setEnabled(bool enabled)
{
    if (enabled != isEnabled()) {
        Widget::setEnabled(enabled);
        invalidate();
    }
}

void PlatformScrollbar::paint(GraphicsContext* graphicsContext, const IntRect& damageRect)
{
    if (graphicsContext->paintingDisabled())
        return;

    // Don't paint anything if the scrollbar doesn't intersect the damage rect.
    if (!frameGeometry().intersects(damageRect))
        return;

    IntRect full = IntRect(x(), y(), width(), height());
    if (full.isEmpty())
        return;
    paintTrack(graphicsContext, full, true, damageRect);
    paintButton(graphicsContext, backButtonRect(), true, damageRect);
    paintButton(graphicsContext, forwardButtonRect(), false, damageRect);
    if (!isEnabled())
        return;

    IntRect track = trackRect();
    if (track.isEmpty())
        return;
    IntRect startTrackRect, thumbRect, endTrackRect;
    splitTrack(track, startTrackRect, thumbRect, endTrackRect);
    paintThumb(graphicsContext, thumbRect, damageRect);
}

static bool scrollbarHasArrowButtons(int length, int thickness)
{
    // 太短的滚动条放不下两端箭头时退回整条轨道，避免滑块被挤没。
    return thickness > 0 && length >= thickness * 2 + 8;
}

IntRect PlatformScrollbar::backButtonRect() const
{
    int thickness = scrollbarThickness();
    int length = (m_orientation == HorizontalScrollbar) ? width() : height();
    if (!scrollbarHasArrowButtons(length, thickness))
        return IntRect();
    if (m_orientation == HorizontalScrollbar)
        return IntRect(x(), y(), thickness, height());
    return IntRect(x(), y(), width(), thickness);
}

IntRect PlatformScrollbar::forwardButtonRect() const
{
    int thickness = scrollbarThickness();
    int length = (m_orientation == HorizontalScrollbar) ? width() : height();
    if (!scrollbarHasArrowButtons(length, thickness))
        return IntRect();
    if (m_orientation == HorizontalScrollbar)
        return IntRect(x() + width() - thickness, y(), thickness, height());
    return IntRect(x(), y() + height() - thickness, width(), thickness);
}

IntRect PlatformScrollbar::trackRect() const
{
    if (width() <= 0 || height() <= 0)
        return IntRect();
    IntRect full(x(), y(), width(), height());
    IntRect back = backButtonRect();
    if (back.isEmpty())
        return full;
    IntRect forward = forwardButtonRect();
    if (m_orientation == HorizontalScrollbar)
        return IntRect(full.x() + back.width(), full.y(),
                       full.width() - back.width() - forward.width(), full.height());
    return IntRect(full.x(), full.y() + back.height(),
                   full.width(), full.height() - back.height() - forward.height());
}

IntRect PlatformScrollbar::thumbRect() const
{
    IntRect beforeThumbRect, thumbRect, afterThumbRect;
    splitTrack(trackRect(), beforeThumbRect, thumbRect, afterThumbRect);
    return thumbRect;
}

void PlatformScrollbar::splitTrack(const IntRect& trackRect, IntRect& beforeThumbRect, IntRect& thumbRect, IntRect& afterThumbRect) const
{
    // 滑块只在两端箭头之间的轨道里移动；箭头按钮单独处理命中与按行滚动。
    int thumbPos = thumbPosition();
    int thumbLen = thumbLength();
    if (m_orientation == HorizontalScrollbar) {
        thumbRect = IntRect(trackRect.x() + thumbPos, trackRect.y(), thumbLen, trackRect.height());
        beforeThumbRect = IntRect(trackRect.x(), trackRect.y(), thumbPos, trackRect.height());
        afterThumbRect = IntRect(thumbRect.x() + thumbRect.width(), trackRect.y(), trackRect.right() - thumbRect.right(), trackRect.height());
    } else {
        thumbRect = IntRect(trackRect.x(), trackRect.y() + thumbPos, trackRect.width(), thumbLen);
        beforeThumbRect = IntRect(trackRect.x(), trackRect.y(), trackRect.width(), thumbPos);
        afterThumbRect = IntRect(trackRect.x(), thumbRect.y() + thumbRect.height(), trackRect.width(), trackRect.bottom() - thumbRect.bottom());
    }
}

int PlatformScrollbar::thumbPosition() const
{
    if (!isEnabled())
        return 0;
    if (m_totalSize <= m_visibleSize)
        return 0;

    int maxPos = trackLength() - thumbLength();
    if (maxPos <= 0)
        return 0;
    return (int)ceilf(m_currentPos * maxPos / (m_totalSize - m_visibleSize));
}

int PlatformScrollbar::thumbLength() const
{
    if (!isEnabled())
        return 0;

    int trackLen = trackLength();
    if (trackLen <= 0 || m_totalSize <= 0)
        return 0;

    float proportion = (float)(m_visibleSize) / m_totalSize;
    int length = (int)ceilf(proportion * trackLen);
    int thickness = (m_orientation == HorizontalScrollbar) ? height() : width();
    int minLength = max(24, thickness * 2 - 2);
    length = max(length, minLength);
    if (length > trackLen)
        length = trackLen;
    return length;
}

int PlatformScrollbar::trackLength() const
{
    IntRect track = trackRect();
    return (m_orientation == HorizontalScrollbar) ? track.width() : track.height();
}

void PlatformScrollbar::paintButton(GraphicsContext* context, const IntRect& rect, bool start, const IntRect& damageRect) const
{
    if (rect.isEmpty() || !damageRect.intersects(rect) || !isEnabled())
        return;

    ScrollbarPart part = start ? BackButtonPart : ForwardButtonPart;
    bool hovered = (m_hoveredPart == part);
    bool pressed = (m_pressedPart == part);

    if (pressed)
        context->fillRect(rect, Color(0, 0, 0, 0x1F));
    else if (hovered)
        context->fillRect(rect, Color(0, 0, 0, 0x0F));

    int thickness = (m_orientation == HorizontalScrollbar) ? height() : width();
    int arrowWidth = max(5, thickness / 2 + 1);
    int arrowHeight = max(4, arrowWidth - 1);
    arrowWidth = min(arrowWidth, max(4, rect.width() - 2));
    arrowHeight = min(arrowHeight, max(3, rect.height() - 2));

    float cx = rect.x() + rect.width() / 2.0f;
    float cy = rect.y() + rect.height() / 2.0f;
    Path path;
    if (m_orientation == HorizontalScrollbar) {
        float baseX = start ? cx + arrowHeight / 2.0f : cx - arrowHeight / 2.0f;
        float tipX = start ? cx - arrowHeight / 2.0f : cx + arrowHeight / 2.0f;
        path.moveTo(FloatPoint(tipX, cy));
        path.addLineTo(FloatPoint(baseX, cy - arrowWidth / 2.0f));
        path.addLineTo(FloatPoint(baseX, cy + arrowWidth / 2.0f));
    } else {
        float baseY = start ? cy + arrowHeight / 2.0f : cy - arrowHeight / 2.0f;
        float tipY = start ? cy - arrowHeight / 2.0f : cy + arrowHeight / 2.0f;
        path.moveTo(FloatPoint(cx, tipY));
        path.addLineTo(FloatPoint(cx - arrowWidth / 2.0f, baseY));
        path.addLineTo(FloatPoint(cx + arrowWidth / 2.0f, baseY));
    }
    path.closeSubpath();
    context->setFillColor(scrollbarThumbColor(hovered, pressed));
    context->fillPath(path);
}

void PlatformScrollbar::paintTrack(GraphicsContext* context, const IntRect& rect, bool, const IntRect& damageRect) const
{
    if (rect.isEmpty() || !damageRect.intersects(rect))
        return;
    // Chrome 的默认轨道是浅灰 #f1f1f1。必须显式铺满：根滚动条在文档客户区外，
    // 不画轨道会露出未初始化的后备缓冲（黑色）。
    context->fillRect(rect, Color(241, 241, 241));
}

void PlatformScrollbar::paintThumb(GraphicsContext* context, const IntRect& rect, const IntRect& damageRect) const
{
    if (rect.isEmpty() || !damageRect.intersects(rect))
        return;

    int thickness = (m_orientation == HorizontalScrollbar) ? height() : width();
    if (thickness <= 0)
        return;

    bool hovered = (m_hoveredPart == ThumbPart);
    bool pressed = (m_pressedPart == ThumbPart);
    int normalThickness = max(4, thickness - 8);
    int visualThickness = normalThickness;
    if (pressed)
        visualThickness = min(thickness - 2, normalThickness + 4);
    else if (hovered)
        visualThickness = min(thickness - 2, normalThickness + 2);
    visualThickness = max(2, min(visualThickness, thickness));
    int inset = (thickness - visualThickness) / 2;

    IntRect visual = rect;
    if (m_orientation == HorizontalScrollbar) {
        visual.setHeight(visualThickness);
        visual.setY(rect.y() + inset);
    } else {
        visual.setWidth(visualThickness);
        visual.setX(rect.x() + inset);
    }

    int radius = min(visual.width(), visual.height()) / 2;
    if (radius < 1)
        radius = 1;
    IntSize corner(radius, radius);
    context->fillRoundedRect(visual, corner, corner, corner, corner, scrollbarThumbColor(hovered, pressed));
}

ScrollbarPart PlatformScrollbar::hitTest(const PlatformMouseEvent& evt)
{
    ScrollbarPart result = NoPart;
    if (!isEnabled())
        return result;

    IntPoint mousePosition = convertFromContainingWindow(evt.pos());
    mousePosition.move(x(), y());
    if (backButtonRect().contains(mousePosition))
        return BackButtonPart;
    if (forwardButtonRect().contains(mousePosition))
        return ForwardButtonPart;
    IntRect track = trackRect();
    if (track.contains(mousePosition)) {
        IntRect beforeThumbRect, thumbRect, afterThumbRect;
        splitTrack(track, beforeThumbRect, thumbRect, afterThumbRect);
        if (beforeThumbRect.contains(mousePosition))
            result = BackTrackPart;
        else if (thumbRect.contains(mousePosition))
            result = ThumbPart;
        else
            result = ForwardTrackPart;
    }
    return result;
}


bool PlatformScrollbar::handleMouseMoveEvent(const PlatformMouseEvent& evt)
{
    if (m_pressedPart == ThumbPart) {
        // Drag the thumb.
        int thumbPos = thumbPosition();
        int thumbLen = thumbLength();
        int trackLen = trackLength();
        int maxPos = trackLen - thumbLen;
        if (maxPos <= 0)
            return true;
        int delta = 0;
        if (m_orientation == HorizontalScrollbar)
            delta = convertFromContainingWindow(evt.pos()).x() - m_pressedPos;
        else
            delta = convertFromContainingWindow(evt.pos()).y() - m_pressedPos;

        if (delta > 0)
            // The mouse moved down/right.
            delta = min(maxPos - thumbPos, delta);
        else if (delta < 0)
            // The mouse moved up/left.
            delta = max(-thumbPos, delta);

        if (delta != 0) {
            setValue((int)ceilf(thumbPos + delta) * (m_totalSize - m_visibleSize) / (trackLen - thumbLen));
            m_pressedPos += thumbPosition() - thumbPos;
        }

        return true;
    }

    if (m_pressedPart != NoPart)
        m_pressedPos = (m_orientation == HorizontalScrollbar ? convertFromContainingWindow(evt.pos()).x() : convertFromContainingWindow(evt.pos()).y());

    ScrollbarPart part = hitTest(evt);
    if (part != m_hoveredPart) {
        if (m_pressedPart != NoPart) {
            if (part == m_pressedPart) {
                // The mouse is moving back over the pressed part.  We
                // need to start up the timer action again.
                startTimerIfNeeded(cNormalTimerDelay);
                invalidatePart(m_pressedPart);
            } else if (m_hoveredPart == m_pressedPart) {
                // The mouse is leaving the pressed part.  Kill our timer
                // if needed.
                stopTimerIfNeeded();
                invalidatePart(m_pressedPart);
            }
        } else {
            invalidatePart(part);
            invalidatePart(m_hoveredPart);
        }
        m_hoveredPart = part;
    }

    return true;
}

bool PlatformScrollbar::handleMouseOutEvent(const PlatformMouseEvent& evt)
{
    invalidatePart(m_hoveredPart);
    m_hoveredPart = NoPart;

    return true;
}

bool PlatformScrollbar::handleMousePressEvent(const PlatformMouseEvent& evt)
{
    m_pressedPart = hitTest(evt);
    m_pressedPos = (m_orientation == HorizontalScrollbar ? convertFromContainingWindow(evt.pos()).x() : convertFromContainingWindow(evt.pos()).y());
    invalidatePart(m_pressedPart);
    autoscrollPressedPart(cInitialTimerDelay);
    return true;
}

bool PlatformScrollbar::handleMouseReleaseEvent(const PlatformMouseEvent& evt)
{
    invalidatePart(m_pressedPart);
    m_pressedPart = NoPart;
    m_pressedPos = 0;
    stopTimerIfNeeded();

    if (parent() && parent()->isFrameView())
        static_cast<FrameView*>(parent())->frame()->eventHandler()->setMousePressed(false);

    return true;
}

void PlatformScrollbar::startTimerIfNeeded(double delay)
{
    // Don't do anything for the thumb.
    if (m_pressedPart == ThumbPart)
        return;

    // Handle the track.  We halt track scrolling once the thumb is level
    // with us.
    if ((m_pressedPart == BackTrackPart || m_pressedPart == ForwardTrackPart) && thumbUnderMouse()) {
        invalidatePart(m_pressedPart);
        m_hoveredPart = ThumbPart;
        return;
    }

    // We can't scroll if we've hit the beginning or end.
    ScrollDirection dir = pressedPartScrollDirection();
    if (dir == ScrollUp || dir == ScrollLeft) {
        if (m_currentPos == 0)
            return;
    } else {
        if (m_currentPos == m_totalSize - m_visibleSize)
            return;
    }

    m_scrollTimer.startOneShot(delay);
}

void PlatformScrollbar::stopTimerIfNeeded()
{
    if (m_scrollTimer.isActive())
        m_scrollTimer.stop();
}

void PlatformScrollbar::autoscrollPressedPart(double delay)
{
    // Don't do anything for the thumb or if nothing was pressed.
    if (m_pressedPart == ThumbPart || m_pressedPart == NoPart)
        return;

    // Handle the track.
    if ((m_pressedPart == BackTrackPart || m_pressedPart == ForwardTrackPart) && thumbUnderMouse()) {
        invalidatePart(m_pressedPart);
        m_hoveredPart = ThumbPart;
        return;
    }

    // Handle the track.
    if (scroll(pressedPartScrollDirection(), pressedPartScrollGranularity()))
        startTimerIfNeeded(delay);
}

void PlatformScrollbar::autoscrollTimerFired(Timer<PlatformScrollbar>*)
{
    autoscrollPressedPart(cNormalTimerDelay);
}

ScrollDirection PlatformScrollbar::pressedPartScrollDirection()
{
    if (m_orientation == HorizontalScrollbar) {
        if (m_pressedPart == BackButtonPart || m_pressedPart == BackTrackPart)
            return ScrollLeft;
        return ScrollRight;
    } else {
        if (m_pressedPart == BackButtonPart || m_pressedPart == BackTrackPart)
            return ScrollUp;
        return ScrollDown;
    }
}

ScrollGranularity PlatformScrollbar::pressedPartScrollGranularity()
{
    if (m_pressedPart == BackButtonPart || m_pressedPart == ForwardButtonPart)
        return ScrollByLine;
    return ScrollByPage;
}

bool PlatformScrollbar::thumbUnderMouse()
{
    // Construct a rect.
    IntRect thumb = thumbRect();
    thumb.move(-x(), -y());
    int begin = (m_orientation == HorizontalScrollbar) ? thumb.x() : thumb.y();
    int end = (m_orientation == HorizontalScrollbar) ? thumb.right() : thumb.bottom();
    return (begin <= m_pressedPos && m_pressedPos < end);
}

int PlatformScrollbar::horizontalScrollbarHeight(ScrollbarControlSize controlSize)
{
    return scrollbarThickness();
}

int PlatformScrollbar::verticalScrollbarWidth(ScrollbarControlSize controlSize)
{
    return scrollbarThickness();
}

IntRect PlatformScrollbar::windowClipRect() const
{
    IntRect clipRect(0, 0, width(), height());
    clipRect = convertToContainingWindow(clipRect);
    if (m_client)
        clipRect.intersect(m_client->windowClipRect());
    return clipRect;
}

Color PlatformScrollbar::cornerColor (void)
{
    return PlatformScrollbar::g_cornerColor;
}

void PlatformScrollbar::paintGripper(GraphicsContext*, const IntRect& rect) const
{
}

IntRect PlatformScrollbar::gripperRect(const IntRect& thumbRect) const
{
    return IntRect();
}

void PlatformScrollbar::themeChanged()
{
}

} // namespace WebCore