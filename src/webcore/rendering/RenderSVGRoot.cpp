/*
    Copyright (C) 2004, 2005, 2007 Nikolas Zimmermann <zimmermann@kde.org>
                  2004, 2005, 2007 Rob Buis <buis@kde.org>
                  2007 Eric Seidel <eric@webkit.org>

    This file is part of the KDE project

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Library General Public
    License as published by the Free Software Foundation; either
    version 2 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Library General Public License for more details.

    You should have received a copy of the GNU Library General Public License
    aint with this library; see the file COPYING.LIB.  If not, write to
    the Free Software Foundation, Inc., 59 Temple Place - Suite 330,
    Boston, MA 02111-1307, USA.
*/

#include "config.h"

#if ENABLE(SVG)
#include "RenderSVGRoot.h"

#include "GraphicsContext.h"
#include "RenderPath.h"
#include "RenderSVGContainer.h"
#include "RenderView.h"
#include "SVGLength.h"
#include "SVGRenderSupport.h"
#include "SVGResourceClipper.h"
#include "SVGResourceFilter.h"
#include "SVGResourceMasker.h"
#include "SVGSVGElement.h"
#include "SVGStyledElement.h"
#include "SVGURIReference.h"

namespace WebCore {

RenderSVGRoot::RenderSVGRoot(SVGStyledElement* node)
    : RenderContainer(node)
{
    setReplaced(true);
}

RenderSVGRoot::~RenderSVGRoot()
{
}

short RenderSVGRoot::lineHeight(bool b, bool isRootLineBox) const
{
    return height() + marginTop() + marginBottom();
}

short RenderSVGRoot::baselinePosition(bool b, bool isRootLineBox) const
{
    return height() + marginTop() + marginBottom();
}

void RenderSVGRoot::layout()
{
    ASSERT(needsLayout());

    calcViewport();

    // Arbitrary affine transforms are incompatible with LayoutState.
    view()->disableLayoutState();

    IntRect oldBounds = m_absoluteBounds;
    IntRect oldOutlineBox;
    bool checkForRepaint = checkForRepaintDuringLayout() && selfNeedsLayout();
    if (checkForRepaint)
        oldOutlineBox = absoluteOutlineBox();

    calcWidth();
    calcHeight();

    /* A root <svg> with `height:auto` (the common `width:100%;height:auto`
     * sizing) takes its height from the viewBox aspect ratio, like an image.
     * The engine has no intrinsic-ratio hook for SVG, so an auto height stayed
     * 0 and the whole graphic was invisible (MiniShell's new-tab watermark:
     * width:100% of a 192px box came out 192x0). */
    if (style()->height().isAuto() && m_height <= 0 && m_width > 0) {
        SVGSVGElement* svgElement = static_cast<SVGSVGElement*>(element());
        FloatRect box = svgElement->viewBox();

        if (getenv("AGB_SVG_DEBUG"))
            fprintf(stderr, "[svgroot] auto height w=%d h=%d vb=%.1fx%.1f\n",
                    m_width, m_height, box.width(), box.height());

        if (box.width() > 0 && box.height() > 0) {
            int contentWidth = m_width - borderLeft() - borderRight() - paddingLeft() - paddingRight();

            if (contentWidth > 0)
                m_height = (int)(contentWidth * box.height() / box.width() + 0.5f)
                         + borderTop() + borderBottom() + paddingTop() + paddingBottom();
        }
    }

    m_absoluteBounds = absoluteClippedOverflowRect();
    SVGSVGElement* svg = static_cast<SVGSVGElement*>(element());
    m_width = static_cast<int>(m_width * svg->currentScale());
    m_height = static_cast<int>(m_height * svg->currentScale());
    
    for (RenderObject* child = firstChild(); child; child = child->nextSibling()) {
        if (selfNeedsLayout()) // either bounds or transform changed, force kids to relayout
            child->setNeedsLayout(true);
        
        child->layoutIfNeeded();
        ASSERT(!child->needsLayout());
    }

    if (checkForRepaint)
        repaintAfterLayoutIfNeeded(oldBounds, oldOutlineBox);

    view()->enableLayoutState();
    setNeedsLayout(false);
}

void RenderSVGRoot::calcPrefWidths()
{
    // RenderContainer's default (inherited by this class until now) is a no-op,
    // so the root <svg> reported a preferred width of 0. Every shrink-to-fit
    // ancestor then collapsed around it: on chat.deepseek.com/sign_in the logo
    // sits in `.ds-sign-in-form__icon { display: -webkit-box; margin: 0 auto }`,
    // so that flex item became 0x0, the centring placed its *left* edge on the
    // container's centre, and the 182px <svg> overflowed to the right - the
    // logo painted 91px right of where Chrome puts it (Chrome: 451..633,
    // agave: 542..724). Treat the root like the replaced box it is.
    ASSERT(prefWidthsDirty());

    int width = calcReplacedWidth() + paddingLeft() + paddingRight() + borderLeft() + borderRight();

    if (style()->width().isPercent() || (style()->width().isAuto() && style()->height().isPercent())) {
        m_minPrefWidth = 0;
        m_maxPrefWidth = width;
    } else
        m_minPrefWidth = m_maxPrefWidth = width;

    setPrefWidthsDirty(false);
}

void RenderSVGRoot::applyContentTransforms(PaintInfo& paintInfo, int parentX, int parentY)
{
    /* Order matters: picasso composes each concatCTM into the *current* user
     * space, so a transform applied later also scales everything applied
     * before it. The viewBox transform (user units -> viewport) must therefore
     * come first and the page position last. The old order applied the origin
     * translation first and the viewBox scale afterwards, which scaled the
     * origin too: with a 182x29 viewBox in a 182x28 box (scale 0.966) every
     * glyph painted `origin * 0.034` left of its layout box - 16px at x=451 on
     * chat.deepseek.com/sign_in, 7px at x=209 in the synthetic page. The
     * geometry (absoluteTransform) never had that scaling, hence boxes and
     * paint disagreed. */
    SVGSVGElement* svg = static_cast<SVGSVGElement*>(element());

    /* The context may already carry an ancestor CSS transform (a child layer
     * inside e.g. a translateX(-50%) search box).  picasso's concatCTM()
     * applies each new matrix after the current one, so keeping that ancestor
     * matrix in place while concatenating the viewBox scale/origin would scale
     * the ancestor translation too (the icon ended up ~30px right / centred).
     * Build the SVG-local transform from identity as before, then prepend the
     * saved ancestor outside it. */
    AffineTransform ancestorMatrix = paintInfo.context->getMatrix();
    paintInfo.context->setMatrix(AffineTransform());

    paintInfo.context->concatCTM(svg->viewBoxToViewTransform(width(), height()));

    if (!viewport().isEmpty())
        paintInfo.context->concatCTM(AffineTransform().translate(viewport().x(), viewport().y()));

    paintInfo.context->concatCTM(AffineTransform().scale(svg->currentScale()));
    paintInfo.context->concatCTM(AffineTransform().translate(svg->currentTranslate().x(), svg->currentTranslate().y()));

    // Translate from parent offsets (html renderers) to a relative transform (svg renderers)
    IntPoint origin;
    origin.move(parentX, parentY);
    origin.move(m_x, m_y);
    origin.move(borderLeft(), borderTop());
    origin.move(paddingLeft(), paddingTop());

    if (origin.x() || origin.y()) {
        paintInfo.context->concatCTM(AffineTransform().translate(origin.x(), origin.y()));
        paintInfo.rect.move(-origin.x(), -origin.y());
    }

    paintInfo.context->concatCTM(ancestorMatrix);

    // Respect scroll offset caused by html parents
    AffineTransform ctm = RenderContainer::absoluteTransform();
    paintInfo.rect.move(static_cast<int>(ctm.e()), static_cast<int>(ctm.f()));

    if (!viewport().isEmpty() && style()->overflowX() != OVISIBLE) {
        // Clip to the *renderer* box (layout px, page zoom already applied),
        // not to viewport() (SVG user units): at zoom != 100% they differ and
        // the content got clipped/shrunk while the box stayed zoomed.
        paintInfo.context->clip(IntRect(0, 0, width(), height()));
    }
}

void RenderSVGRoot::paint(PaintInfo& paintInfo, int parentX, int parentY)
{
    if (paintInfo.context->paintingDisabled())
        return;

    if (getenv("AGB_LAYER_TRACE"))
        fprintf(stderr, "[svgroot] paint parent=%d,%d m=%d,%d w=%d h=%d matrix=(%g,%g,%g,%g,%g,%g)\n",
                parentX, parentY, m_x, m_y, width(), height(),
                paintInfo.context->getMatrix().a(), paintInfo.context->getMatrix().b(),
                paintInfo.context->getMatrix().c(), paintInfo.context->getMatrix().d(),
                paintInfo.context->getMatrix().e(), paintInfo.context->getMatrix().f());

    // Be sure that our viewport size, didn't depend on ourselves!
    // If that is true, we have a null viewport() here, and need to recalculate.
    if (viewport().isEmpty())
        calcViewport();

    // A value of zero disables rendering of the element. 
    if (viewport().width() <= 0. || viewport().height() <= 0.)
        return;

    // This should only exist for <svg> renderers
    if (hasBoxDecorations() && (paintInfo.phase == PaintPhaseForeground || paintInfo.phase == PaintPhaseSelection)) 
        paintBoxDecorations(paintInfo, m_x + parentX, m_y + parentY);

    if (!firstChild()) {
#if ENABLE(SVG_EXPERIMENTAL_FEATURES)
        // Spec: groups w/o children still may render filter content.
        const SVGRenderStyle* svgStyle = style()->svgStyle();
        AtomicString filterId(SVGURIReference::getTarget(svgStyle->filter()));
        SVGResourceFilter* filter = getFilterById(document(), filterId);
        if (!filter)
#endif
            return;
    }

    RenderObject::PaintInfo childPaintInfo(paintInfo);
    childPaintInfo.context->save();
 
    applyContentTransforms(childPaintInfo, parentX, parentY);

    SVGResourceFilter* filter = 0;

    FloatRect boundingBox = relativeBBox(true);
    if (childPaintInfo.phase == PaintPhaseForeground)
        prepareToRenderSVGContent(this, childPaintInfo, boundingBox, filter);        

    RenderContainer::paint(childPaintInfo, 0, 0);
    if (childPaintInfo.phase == PaintPhaseForeground)
        finishRenderSVGContent(this, childPaintInfo, boundingBox, filter, paintInfo.context);

    childPaintInfo.context->restore();
    
    if ((childPaintInfo.phase == PaintPhaseOutline || childPaintInfo.phase == PaintPhaseSelfOutline) && style()->outlineWidth() && style()->visibility() == VISIBLE)
        paintOutline(childPaintInfo.context, m_absoluteBounds.x(), m_absoluteBounds.y(), m_absoluteBounds.width(), m_absoluteBounds.height(), style());
}

FloatRect RenderSVGRoot::viewport() const
{
    return m_viewport;
}

void RenderSVGRoot::calcViewport()
{
    SVGElement* svgelem = static_cast<SVGElement*>(element());
    if (svgelem->hasTagName(SVGNames::svgTag)) {
        SVGSVGElement* svg = static_cast<SVGSVGElement*>(element());

        if (!selfNeedsLayout() && !svg->hasRelativeValues())
            return;

        float w = svg->width().value();
        float h = svg->height().value();
        m_viewport = FloatRect(0, 0, w, h);
    }
}

IntRect RenderSVGRoot::absoluteClippedOverflowRect()
{
    IntRect repaintRect;

    for (RenderObject* current = firstChild(); current != 0; current = current->nextSibling())
        repaintRect.unite(current->absoluteClippedOverflowRect());

#if ENABLE(SVG_EXPERIMENTAL_FEATURES)
    // Filters can expand the bounding box
    SVGResourceFilter* filter = getFilterById(document(), SVGURIReference::getTarget(style()->svgStyle()->filter()));
    if (filter)
        repaintRect.unite(enclosingIntRect(filter->filterBBoxForItemBBox(repaintRect)));
#endif

    return repaintRect;
}

void RenderSVGRoot::addFocusRingRects(GraphicsContext* graphicsContext, int, int)
{
    graphicsContext->addFocusRingRect(m_absoluteBounds);
}

void RenderSVGRoot::absoluteRects(Vector<IntRect>& rects, int, int)
{
    for (RenderObject* current = firstChild(); current != 0; current = current->nextSibling())
        current->absoluteRects(rects, 0, 0);
}

AffineTransform RenderSVGRoot::absoluteTransform() const
{
    AffineTransform ctm = RenderContainer::absoluteTransform();
    ctm.translate(m_x, m_y);
    SVGSVGElement* svg = static_cast<SVGSVGElement*>(element());
    ctm.scale(svg->currentScale());
    ctm.translate(svg->currentTranslate().x(), svg->currentTranslate().y());
    ctm.translate(viewport().x(), viewport().y());
    return svg->viewBoxToViewTransform(width(), height()) * ctm;
}

FloatRect RenderSVGRoot::relativeBBox(bool includeStroke) const
{
    FloatRect rect;
    
    RenderObject* current = firstChild();
    for (; current != 0; current = current->nextSibling()) {
        FloatRect childBBox = current->relativeBBox(includeStroke);
        FloatRect mappedBBox = current->localTransform().mapRect(childBBox);
        // <svg> can have a viewBox contributing to the bbox
        if (current->isSVGContainer())
            mappedBBox = static_cast<RenderSVGContainer*>(current)->viewportTransform().mapRect(mappedBBox);
        rect.unite(mappedBBox);
    }

    return rect;
}

AffineTransform RenderSVGRoot::localTransform() const
{
    return AffineTransform();
}

bool RenderSVGRoot::nodeAtPoint(const HitTestRequest& request, HitTestResult& result, int _x, int _y, int _tx, int _ty, HitTestAction hitTestAction)
{
    AffineTransform ctm = RenderContainer::absoluteTransform();

    int sx = (_tx - static_cast<int>(ctm.e())); // scroll offset
    int sy = (_ty - static_cast<int>(ctm.f())); // scroll offset
 
    if (!viewport().isEmpty()
        && style()->overflowX() == OHIDDEN
        && style()->overflowY() == OHIDDEN) {
        int tx = m_x - _tx + sx;
        int ty = m_y - _ty + sy;

        // Check if we need to do anything at all.
        IntRect overflowBox = overflowRect(false);
        overflowBox.move(tx, ty);
        ctm.translate(viewport().x(), viewport().y());
        double localX, localY;
        ctm.inverse().map(_x - _tx, _y - _ty, &localX, &localY);
        if (!overflowBox.contains((int)localX, (int)localY))
            return false;
    }

    for (RenderObject* child = lastChild(); child; child = child->previousSibling()) {
        if (child->nodeAtPoint(request, result, _x - sx, _y - sy, 0, 0, hitTestAction)) {
            updateHitTestResult(result, IntPoint(_x - _tx, _y - _ty));
            return true;
        }
    }
    
    // The root <svg> is a hit target of its own: browsers return the svg
    // element for a point inside its box even where no child paints (e.g. the
    // gaps between the letters of a wordmark). Forwarding only to children
    // made the element unreachable - hovering the logo's box reported the
    // <div> behind it, and the inspector could never select the svg itself.
    if (hitTestAction == HitTestForeground) {
        int ax, ay;
        absolutePosition(ax, ay);
        if (IntRect(ax, ay, width(), height()).contains(_x, _y)) {
            updateHitTestResult(result, IntPoint(_x - ax, _y - ay));
            return true;
        }
    }

    // Spec: Only graphical elements can be targeted by the mouse, period.
    // 16.4: "If there are no graphics elements whose relevant graphics content is under the pointer (i.e., there is no target element), the event is not dispatched."
    return false;
}

}

#endif // ENABLE(SVG)

// vim:ts=4:noet
