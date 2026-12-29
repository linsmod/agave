/*
 * CSS Grid layout (row-major auto placement) for agave's WebCore.
 *
 * Supports the subset the Argus UI needs:
 *   grid-template-columns: repeat()/repeat(auto-fill,...)/minmax()/fr/px/
 *   max-content/auto, gap/row-gap/column-gap, align-items (stretch,
 *   center, end/start/baseline), grid-auto-rows (fixed px),
 *   grid-column / grid-row (line numbers, negative lines, span N),
 *   grid-template-areas + grid-area (named regions and 4-line form),
 *   grid-template-rows (px / fr / auto / minmax track sizing).
 * grid-auto-flow is not implemented.
 */

#ifndef RenderGrid_h
#define RenderGrid_h

#include "RenderBlock.h"

namespace WebCore {

class RenderGrid : public RenderBlock {
public:
    RenderGrid(Node*);
    virtual ~RenderGrid();

    virtual const char* renderName() const { return "RenderGrid"; }

    virtual void calcPrefWidths();
    virtual void layoutBlock(bool relayoutChildren);

    virtual bool avoidsFloats() const { return true; }
    virtual bool isGrid() const { return true; }
    virtual bool isFlexingChildren() const { return m_layingOutChildren; }

protected:
    void layoutGrid(bool relayoutChildren);
    void placeChild(RenderObject* child, int x, int y);

    bool m_layingOutChildren;
    int m_preGridHeight;
};

} // namespace WebCore

#endif