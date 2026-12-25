/*
 * CSS Grid layout (row-major auto placement) for agave's WebCore.
 */

#include "config.h"
#include "RenderGrid.h"

#include "RenderBox.h"
#include "RenderLayer.h"
#include "RenderView.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace std;

namespace WebCore {

namespace {

struct GridTrack {
    // 0: fixed px; 1: flexible (min px .. max fr); 2: intrinsic (max-content)
    int kind;
    int px;
    float fr;
    GridTrack() : kind(0), px(0), fr(0.0f) {}
};

struct ParsedGrid {
    vector<GridTrack> tracks;
    bool autoFill;
    GridTrack autoFillTrack;
    ParsedGrid() : autoFill(false) {}
};

string toStd(const String& s)
{
    string out;
    const UChar* p = s.characters();
    int n = s.length();
    out.reserve(n);
    for (int i = 0; i < n; ++i) {
        UChar c = p[i];
        out.push_back(c < 128 ? (char)c : ' ');
    }
    return out;
}

string trimStr(const string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) ++a;
    while (b > a && isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}

string lowerStr(string s)
{
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = (char)tolower((unsigned char)s[i]);
    return s;
}

bool startsWith(const string& s, const char* prefix)
{
    size_t n = strlen(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

bool endsWith(const string& s, const char* suffix)
{
    size_t n = strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

float numberPrefix(const string& s)
{
    return (float)atof(s.c_str());
}

// Split on a separator that appears outside parentheses.
void splitTopLevel(const string& s, char sep, vector<string>& out)
{
    int depth = 0;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '(') ++depth;
        else if (c == ')') { if (depth > 0) --depth; }
        else if (c == sep && depth == 0) {
            out.push_back(s.substr(start, i - start));
            start = i + 1;
        }
    }
    out.push_back(s.substr(start));
}

// Split a track list into tokens on whitespace outside parentheses.
vector<string> splitTracks(const string& s)
{
    vector<string> out;
    int depth = 0;
    string cur;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '(') { ++depth; cur.push_back(c); }
        else if (c == ')') { if (depth > 0) --depth; cur.push_back(c); }
        else if (isspace((unsigned char)c) && depth == 0) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else
            cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

static int scaleGridPx(int px, float zoom)
{
    if (px <= 0 || zoom <= 0.0f || zoom == 1.0f)
        return px;
    return (int)(px * zoom + 0.5f);
}

void parseTrackToken(const string& rawToken, vector<GridTrack>& out, float zoom)
{
    string tok = lowerStr(trimStr(rawToken));
    if (tok.empty())
        return;

    if (startsWith(tok, "repeat(") && tok[tok.size() - 1] == ')') {
        string inner = tok.substr(7, tok.size() - 8);
        vector<string> parts;
        splitTopLevel(inner, ',', parts);
        if (parts.size() < 2)
            return;
        string countStr = lowerStr(trimStr(parts[0]));
        string body;
        for (size_t i = 1; i < parts.size(); ++i) {
            if (i > 1) body += ",";
            body += parts[i];
        }
        vector<string> bodyTokens = splitTracks(body);
        vector<GridTrack> bodyTracks;
        for (size_t i = 0; i < bodyTokens.size(); ++i)
            parseTrackToken(bodyTokens[i], bodyTracks, zoom);
        if (bodyTracks.empty())
            return;
        int count = 0;
        if (countStr == "auto-fill" || countStr == "auto-fit") {
            // Expanded by the caller using the container width; at parse time
            // emit one placeholder copy so the track exists.
            count = 1;
        } else {
            count = atoi(countStr.c_str());
        }
        if (count < 1) count = 1;
        if (count > 64) count = 64;
        for (int i = 0; i < count; ++i)
            for (size_t j = 0; j < bodyTracks.size(); ++j)
                out.push_back(bodyTracks[j]);
        return;
    }

    if (startsWith(tok, "minmax(") && tok[tok.size() - 1] == ')') {
        string inner = tok.substr(7, tok.size() - 8);
        vector<string> parts;
        splitTopLevel(inner, ',', parts);
        if (parts.size() < 2)
            return;
        string lo = lowerStr(trimStr(parts[0]));
        string hi = lowerStr(trimStr(parts[1]));

        GridTrack t;
        bool minIntrinsic = (lo == "auto" || lo == "max-content" || lo == "min-content");
        if (endsWith(lo, "fr"))
            t.px = (int)(numberPrefix(lo) * 0.0f); // min in fr: treat as 0
        else if (endsWith(lo, "px"))
            t.px = (int)numberPrefix(lo);
        else if (!minIntrinsic)
            t.px = (int)numberPrefix(lo);
        if (t.px < 0) t.px = 0;

        if (endsWith(hi, "fr")) {
            t.kind = 1;
            t.fr = numberPrefix(hi);
        } else if (endsWith(hi, "px")) {
            t.kind = 0;
            int hiPx = (int)numberPrefix(hi);
            if (hiPx > t.px) t.px = hiPx;
        } else {
            // max-content / min-content / auto, or a bare number.
            if (hi == "auto" || hi == "max-content" || hi == "min-content")
                t.kind = 2;
            else {
                t.kind = 0;
                int hiPx = (int)numberPrefix(hi);
                if (hiPx > t.px) t.px = hiPx;
            }
        }
        t.px = scaleGridPx(t.px, zoom);
        out.push_back(t);
        return;
    }

    GridTrack t;
    if (endsWith(tok, "fr")) {
        t.kind = 1;
        t.fr = numberPrefix(tok);
        t.px = 0;
    } else if (endsWith(tok, "px")) {
        t.kind = 0;
        t.px = (int)numberPrefix(tok);
    } else if (tok == "auto" || tok == "max-content" || tok == "min-content") {
        t.kind = 2;
    } else if (tok[0] == '-' || isdigit((unsigned char)tok[0])) {
        t.kind = 0;
        t.px = (int)numberPrefix(tok);
    } else {
        t.kind = 2;
    }
    if (t.px < 0) t.px = 0;
    t.px = scaleGridPx(t.px, zoom);
    out.push_back(t);
}

ParsedGrid parseTrackList(const String& str, float zoom)
{
    ParsedGrid result;
    string s = lowerStr(trimStr(toStd(str)));
    if (s.empty() || s == "none")
        return result;

    // Scan top-level tokens so repeat(auto-fill, ...) can be recognized and
    // handed to the caller for width-dependent expansion.
    vector<string> tokens = splitTracks(s);
    for (size_t i = 0; i < tokens.size(); ++i) {
        string tok = lowerStr(trimStr(tokens[i]));
        if (startsWith(tok, "repeat(") && tok[tok.size() - 1] == ')') {
            string inner = tok.substr(7, tok.size() - 8);
            vector<string> parts;
            splitTopLevel(inner, ',', parts);
            if (parts.size() >= 2) {
                string countStr = lowerStr(trimStr(parts[0]));
                if (countStr == "auto-fill" || countStr == "auto-fit") {
                    string body;
                    for (size_t k = 1; k < parts.size(); ++k) {
                        if (k > 1) body += ",";
                        body += parts[k];
                    }
                    vector<string> bodyTokens = splitTracks(body);
                    vector<GridTrack> bodyTracks;
                    for (size_t k = 0; k < bodyTokens.size(); ++k)
                        parseTrackToken(bodyTokens[k], bodyTracks, zoom);
                    if (!bodyTracks.empty()) {
                        result.autoFill = true;
                        result.autoFillTrack = bodyTracks[0];
                    }
                    continue;
                }
            }
        }
        parseTrackToken(tok, result.tracks, zoom);
    }
    return result;
}

} // namespace

RenderGrid::RenderGrid(Node* node)
    : RenderBlock(node)
    , m_layingOutChildren(false)
    , m_preGridHeight(0)
{
    setChildrenInline(false);
}

RenderGrid::~RenderGrid()
{
}

void RenderGrid::calcPrefWidths()
{
    ASSERT(prefWidthsDirty());

    int borderAndPadding = borderLeft() + borderRight() + paddingLeft() + paddingRight();
    if (style()->width().isFixed() && style()->width().value() > 0) {
        m_minPrefWidth = m_maxPrefWidth = calcContentBoxWidth(style()->width().value());
    } else {
        int gap = 0;
        if (style()->flexColumnGap().isFixed())
            gap = max(0, style()->flexColumnGap().value());

        ParsedGrid parsed = parseTrackList(style()->gridTemplateColumns(), style()->effectiveZoom());
        vector<GridTrack> specs = parsed.tracks;
        if (parsed.autoFill) {
            specs.clear();
            specs.push_back(parsed.autoFillTrack);
        }
        if (specs.empty()) {
            GridTrack t;
            t.kind = 1;
            t.fr = 1.0f;
            specs.push_back(t);
        }

        int minW = 0, maxW = 0;
        for (size_t i = 0; i < specs.size(); ++i) {
            const GridTrack& t = specs[i];
            int w = t.px;
            if (t.kind == 2) w = 0;
            minW += w;
            maxW += w;
        }
        if (specs.size() > 1) {
            minW += gap * (int)(specs.size() - 1);
            maxW += gap * (int)(specs.size() - 1);
        }
        m_minPrefWidth = minW;
        m_maxPrefWidth = maxW;
    }

    if (style()->minWidth().isFixed() && style()->minWidth().value() > 0) {
        m_maxPrefWidth = max(m_maxPrefWidth, calcContentBoxWidth(style()->minWidth().value()));
        m_minPrefWidth = max(m_minPrefWidth, calcContentBoxWidth(style()->minWidth().value()));
    }
    if (style()->maxWidth().isFixed() && style()->maxWidth().value() != undefinedLength) {
        m_maxPrefWidth = min(m_maxPrefWidth, calcContentBoxWidth(style()->maxWidth().value()));
        m_minPrefWidth = min(m_minPrefWidth, calcContentBoxWidth(style()->maxWidth().value()));
    }

    m_minPrefWidth += borderAndPadding;
    m_maxPrefWidth += borderAndPadding;
    setPrefWidthsDirty(false);
}

void RenderGrid::layoutBlock(bool relayoutChildren)
{
    ASSERT(needsLayout());

    if (!relayoutChildren && layoutOnlyPositionedObjects())
        return;

    IntRect oldBounds;
    IntRect oldOutlineBox;
    bool checkForRepaint = checkForRepaintDuringLayout();
    if (checkForRepaint) {
        oldBounds = absoluteClippedOverflowRect();
        oldOutlineBox = absoluteOutlineBox();
    }

    view()->pushLayoutState(this, IntSize(m_x, m_y));

    int previousWidth = m_width;
    int previousHeight = m_height;

    calcWidth();
    if (style()->height().isAuto())
        m_height = 0;
    calcHeight();
    m_overflowWidth = m_width;

    if (previousWidth != m_width || previousHeight != m_height)
        relayoutChildren = true;

    m_preGridHeight = m_height;
    m_height = 0;
    m_overflowHeight = 0;
    m_overflowLeft = 0;
    m_overflowTop = 0;
    m_layingOutChildren = false;

    initMaxMarginValues();

    if (scrollsOverflow()) {
        if (style()->overflowX() == OSCROLL)
            m_layer->setHasHorizontalScrollbar(true);
        if (style()->overflowY() == OSCROLL)
            m_layer->setHasVerticalScrollbar(true);
    }

    layoutGrid(relayoutChildren);

    int oldHeight = m_height;
    calcHeight();
    if (oldHeight != m_height) {
        if (m_overflowHeight > m_height)
            m_overflowHeight -= (borderBottom() + paddingBottom() + horizontalScrollbarHeight());
        if (m_overflowHeight < m_height)
            m_overflowHeight = m_height;
    }
    if (previousHeight != m_height)
        relayoutChildren = true;

    layoutPositionedObjects(relayoutChildren || isRoot());

    if (!isFloatingOrPositioned() && m_height == 0) {
        int pos = maxTopPosMargin();
        int neg = maxTopNegMargin();
        if (maxBottomPosMargin() > pos)
            pos = maxBottomPosMargin();
        if (maxBottomNegMargin() > neg)
            neg = maxBottomNegMargin();
        setMaxTopMargins(pos, neg);
        setMaxBottomMargins(0, 0);
    }

    if (m_overflowWidth < m_width)
        m_overflowWidth = m_width;

    if (!hasOverflowClip()) {
        if (ShadowData* boxShadow = style()->boxShadow()) {
            m_overflowLeft = min(m_overflowLeft, boxShadow->x - boxShadow->blur);
            m_overflowWidth = max(m_overflowWidth, m_width + boxShadow->x + boxShadow->blur);
            m_overflowTop = min(m_overflowTop, boxShadow->y - boxShadow->blur);
            m_overflowHeight = max(m_overflowHeight, m_height + boxShadow->y + boxShadow->blur);
        }
    }

    view()->popLayoutState();

    if (hasOverflowClip())
        m_layer->updateScrollInfoAfterLayout();

    if (checkForRepaint)
        repaintAfterLayoutIfNeeded(oldBounds, oldOutlineBox);

    setNeedsLayout(false);
}

void RenderGrid::layoutGrid(bool relayoutChildren)
{
    const int contentLeft = borderLeft() + paddingLeft();
    const int contentTop = borderTop() + paddingTop();
    const int innerWidth = max(0, contentWidth());
    const int innerHeight = max(0, m_preGridHeight - borderTop() - borderBottom() - paddingTop() - paddingBottom());
    int columnGap = max(0, style()->flexColumnGap().calcValue(innerWidth));
    int rowGap = max(0, style()->flexRowGap().calcValue(innerHeight));

    Vector<RenderObject*> items;
    for (RenderObject* child = firstChild(); child; child = child->nextSibling()) {
        if (child->isPositioned()) {
            child->containingBlock()->insertPositionedObject(child);
            if (child->hasStaticX())
                child->setStaticX(contentLeft);
            if (child->hasStaticY())
                child->setStaticY(contentTop);
            continue;
        }
        items.append(child);
    }

    if (items.isEmpty()) {
        m_height = borderTop() + paddingTop() + paddingBottom() + borderBottom();
        return;
    }

    ParsedGrid parsed = parseTrackList(style()->gridTemplateColumns(), style()->effectiveZoom());
    vector<GridTrack> specs = parsed.tracks;
    bool autoFill = parsed.autoFill;
    GridTrack autoFillTrack = parsed.autoFillTrack;

    int n = (int)specs.size();
    if (autoFill) {
        int minW = autoFillTrack.px;
        if (autoFillTrack.kind == 0 && minW <= 0)
            minW = 1;
        if (autoFillTrack.kind == 1 && minW <= 0)
            minW = 1;
        if (minW < 1) minW = 1;
        int stride = minW + columnGap;
        int count = stride > 0 ? (innerWidth + columnGap) / stride : 1;
        if (count < 1) count = 1;
        if (count > 64) count = 64;
        specs.clear();
        for (int i = 0; i < count; ++i)
            specs.push_back(autoFillTrack);
    }
    if (specs.empty()) {
        GridTrack t;
        t.kind = 1;
        t.fr = 1.0f;
        specs.push_back(t);
    }
    n = (int)specs.size();

    m_layingOutChildren = true;

    int itemCount = (int)items.size();

    bool needsIntrinsic = false;
    for (int c = 0; c < n; ++c) {
        if (specs[c].kind == 2) {
            needsIntrinsic = true;
            break;
        }
    }

    // Pre-pass: give every item its natural width so maxPrefWidth() is valid
    // for intrinsic (max-content) columns. Grids whose tracks are all fixed or
    // flexible do not read maxPrefWidth at all, so skip the extra layout pass.
    vector<int> intrinsicMax(n, 0);
    if (needsIntrinsic) {
        for (int i = 0; i < itemCount; ++i) {
            RenderObject* child = items[i];
            child->setOverrideSize(-1);
            child->setGridHeightOverride(-1);
            child->calcVerticalMargins();
            child->setChildNeedsLayout(true, false);
            child->layoutIfNeeded();
        }
        for (int i = 0; i < itemCount; ++i) {
            int c = i % n;
            RenderObject* child = items[i];
            int pref = child->maxPrefWidth() + child->marginLeft() + child->marginRight();
            if (pref > intrinsicMax[c])
                intrinsicMax[c] = pref;
        }
    }

    vector<int> widths(n, 0);
    int occupied = 0;
    float frSum = 0.0f;
    for (int c = 0; c < n; ++c) {
        GridTrack& t = specs[c];
        if (t.kind == 0) {
            widths[c] = max(0, t.px);
        } else if (t.kind == 2) {
            widths[c] = max(0, intrinsicMax[c]);
        } else {
            widths[c] = max(0, t.px);
            frSum += max(0.0f, t.fr);
        }
        occupied += widths[c];
    }

    int gapTotal = columnGap * (n - 1);
    int freeForFr = innerWidth - gapTotal - occupied;
    if (freeForFr > 0 && frSum > 0.0f) {
        int lastFlex = -1;
        for (int c = 0; c < n; ++c)
            if (specs[c].kind == 1) lastFlex = c;
        int distributed = 0;
        for (int c = 0; c < n; ++c) {
            if (specs[c].kind != 1) continue;
            int add;
            if (c == lastFlex)
                add = freeForFr - distributed;
            else
                add = (int)(freeForFr * (max(0.0f, specs[c].fr) / frSum) + 0.5f);
            if (add < 0) add = 0;
            widths[c] += add;
            distributed += add;
        }
        if (distributed != freeForFr && lastFlex >= 0)
            widths[lastFlex] += freeForFr - distributed;
    }

    int rows = (itemCount + n - 1) / n;

    int autoRowPx = 0;
    ParsedGrid autoRows = parseTrackList(style()->gridAutoRows(), style()->effectiveZoom());
    if (!autoRows.tracks.empty() && autoRows.tracks[0].kind == 0 && autoRows.tracks[0].px > 0)
        autoRowPx = autoRows.tracks[0].px;

    vector<int> rowH(rows, 0);

    bool definiteHeight = innerHeight > 0;
    int totalRowsHeight = 0;

    // A single row in a definite-height container gets the whole content box
    // (the common panel/table-row grid), so there is nothing to measure: laying
    // children out again at the column width would only duplicate the final
    // pass.
    if (definiteHeight && rows == 1) {
        rowH[0] = innerHeight;
        totalRowsHeight = innerHeight;
    } else {
        // Measurement pass: lay items out at their column width (auto width items
        // stretch to the cell minus margins), collect each row's natural height.
        for (int i = 0; i < itemCount; ++i) {
            int c = i % n;
            int r = i / n;
            RenderObject* child = items[i];
            bool childDirty = child->needsLayout();
            int cellW = -1;
            if (child->style()->width().isAuto()) {
                cellW = widths[c] - child->marginLeft() - child->marginRight();
                if (cellW < 0) cellW = 0;
            }
            if (!childDirty && (cellW < 0 || child->width() == cellW)) {
                // Already laid out at this column width (and untouched).
            } else {
                child->setOverrideSize(-1);
                child->setGridHeightOverride(-1);
                if (cellW >= 0)
                    child->setOverrideSize(cellW);
                child->setChildNeedsLayout(true, false);
                child->layoutIfNeeded();
            }
            int h = child->height() + child->marginTop() + child->marginBottom();
            if (autoRowPx > 0 && h < autoRowPx)
                h = autoRowPx;
            if (h > rowH[r])
                rowH[r] = h;
        }

        totalRowsHeight = rowGap * (rows - 1);
        for (int r = 0; r < rows; ++r)
            totalRowsHeight += rowH[r];

        if (definiteHeight) {
            if (totalRowsHeight < innerHeight) {
                int extra = innerHeight - totalRowsHeight;
                int each = extra / rows;
                for (int r = 0; r < rows; ++r)
                    rowH[r] += each;
                rowH[rows - 1] += extra - each * rows;
                totalRowsHeight = innerHeight;
            }
        }
    }

    int align = style()->boxAlign();
    int y = contentTop;
    for (int r = 0; r < rows; ++r) {
        int x = contentLeft;
        for (int c = 0; c < n; ++c) {
            int i = r * n + c;
            if (i >= itemCount)
                break;
            RenderObject* child = items[i];
            bool childDirty = child->needsLayout();
            int cellW = -1;
            if (child->style()->width().isAuto()) {
                cellW = widths[c] - child->marginLeft() - child->marginRight();
                if (cellW < 0) cellW = 0;
            }
            int stretchH = rowH[r] - child->marginTop() - child->marginBottom();
            int desiredH = -1;
            if (align == BSTRETCH && child->style()->height().isAuto() && stretchH > 0)
                desiredH = stretchH;
            bool widthChanged = cellW >= 0 && child->width() != cellW;
            bool heightChanged = desiredH >= 0 && child->height() != desiredH;
            if (childDirty || widthChanged || heightChanged) {
                child->setOverrideSize(-1);
                child->setGridHeightOverride(-1);
                if (cellW >= 0)
                    child->setOverrideSize(cellW);
                if (desiredH >= 0)
                    child->setGridHeightOverride(desiredH);
                child->setChildNeedsLayout(true, false);
                child->layoutIfNeeded();
            } else {
                child->setOverrideSize(-1);
                child->setGridHeightOverride(-1);
            }

            int px = x + child->marginLeft();
            int itemH = child->height() + child->marginTop() + child->marginBottom();
            int py;
            if (align == BCENTER)
                py = y + child->marginTop() + max(0, (rowH[r] - itemH) / 2);
            else if (align == BEND)
                py = y + rowH[r] - child->marginBottom() - child->height();
            else
                py = y + child->marginTop();

            placeChild(child, px, py);

            if (px < m_overflowLeft)
                m_overflowLeft = px;
            if (py < m_overflowTop)
                m_overflowTop = py;
            if (px + child->width() > m_overflowWidth)
                m_overflowWidth = px + child->width();
            if (py + child->height() > m_overflowHeight)
                m_overflowHeight = py + child->height();

            // Restore the item's own style-driven sizing after this pass.
            child->setOverrideSize(-1);
            child->setGridHeightOverride(-1);

            x += widths[c] + columnGap;
        }
        y += rowH[r] + rowGap;
    }

    m_height = contentTop + totalRowsHeight + paddingBottom() + borderBottom();
    m_layingOutChildren = false;
}

void RenderGrid::placeChild(RenderObject* child, int x, int y)
{
    IntRect oldRect(child->xPos(), child->yPos(), child->width(), child->height());
    child->setPos(x, y);
    if (!selfNeedsLayout() && child->checkForRepaintDuringLayout())
        child->repaintDuringLayoutIfMoved(oldRect);
}

} // namespace WebCore