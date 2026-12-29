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

struct GridPlacement {
    int col;
    int colSpan;
    int row;
    int rowSpan;
    GridPlacement() : col(0), colSpan(1), row(0), rowSpan(1) {}
};

/* Parse one side of `grid-column: <start> / <end>`: a line number
 * (1-based, negative counts from the end) or `span N`. */
static void gridParseSide(const string& raw, int total, int& line, int& span)
{
    string s = lowerStr(trimStr(raw));
    line = -1;
    span = 0;
    if (s.empty() || s == "auto")
        return;
    if (startsWith(s, "span ")) {
        span = atoi(s.c_str() + 5);
        if (span < 1) span = 1;
        return;
    }
    if (s[0] == '-' || isdigit((unsigned char)s[0])) {
        int v = atoi(s.c_str());
        if (v > 0)
            line = v - 1;
        else if (v < 0)
            line = total + 1 + v;   /* -1 -> total (the end line) */
    }
}

static void gridParsePlacement(const String& raw, int totalTracks, int& start, int& span)
{
    string s = lowerStr(trimStr(toStd(raw)));
    start = -1;
    span = 1;
    if (s.empty() || s == "auto" || s == "none")
        return;
    vector<string> parts;
    splitTopLevel(s, '/', parts);
    int l1 = -1, s1 = 0, l2 = -1, s2 = 0;
    gridParseSide(parts[0], totalTracks, l1, s1);
    if (parts.size() > 1)
        gridParseSide(parts[1], totalTracks, l2, s2);
    if (s1 > 0 && l2 >= 0) {
        span = s1;
        start = l2 - s1;
    } else if (s2 > 0) {
        span = s2;
        start = l1;
    } else if (l1 >= 0 && l2 >= 0) {
        start = l1;
        span = l2 - l1;
    } else if (l1 >= 0) {
        start = l1;
        span = 1;
    } else if (s1 > 0) {
        span = s1;
    }
    if (span < 1) span = 1;
    if (totalTracks > 0) {
        if (span > totalTracks) span = totalTracks;
        if (start >= totalTracks) start = totalTracks - 1;
        if (start >= 0 && start + span > totalTracks) span = totalTracks - start;
    }
}

struct GridAreaRect {
    int row, col, rowSpan, colSpan;
    GridAreaRect() : row(0), col(0), rowSpan(1), colSpan(1) {}
};

struct GridAreas {
    int rows, cols;
    vector<string> names;
    vector<GridAreaRect> rects;
    GridAreas() : rows(0), cols(0) {}
    const GridAreaRect* find(const string& name) const
    {
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == name)
                return &rects[i];
        return 0;
    }
};

/* Parse `grid-template-areas: "top top" "left center"` into a matrix of
 * named rectangles. Quoted strings arrive already serialised by valueText(). */
static GridAreas gridParseTemplateAreas(const String& raw)
{
    GridAreas out;
    string s = trimStr(toStd(raw));
    if (s.empty() || lowerStr(s) == "none" || lowerStr(s) == "initial")
        return out;

    vector<string> rowTexts;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '"' || s[i] == '\'') {
            char q = s[i++];
            size_t start = i;
            while (i < s.size() && s[i] != q)
                ++i;
            rowTexts.push_back(s.substr(start, i - start));
            if (i < s.size())
                ++i;
        } else {
            ++i;
        }
    }
    if (rowTexts.empty())
        rowTexts.push_back(s);

    struct Bounds {
        string name;
        int r1, c1, r2, c2;
    };
    vector<Bounds> bounds;
    int maxCols = 0;
    int rowCount = (int)min<size_t>(rowTexts.size(), 64);
    for (int r = 0; r < rowCount; ++r) {
        vector<string> cells;
        string cur;
        for (size_t k = 0; k < rowTexts[r].size(); ++k) {
            unsigned char ch = (unsigned char)rowTexts[r][k];
            if (isspace(ch)) {
                if (!cur.empty()) {
                    cells.push_back(cur);
                    cur.clear();
                }
            } else {
                cur += (char)ch;
            }
        }
        if (!cur.empty())
            cells.push_back(cur);
        if ((int)cells.size() > maxCols)
            maxCols = (int)cells.size();
        for (size_t c = 0; c < cells.size() && c < 64; ++c) {
            string name = lowerStr(cells[c]);
            bool allDots = true;
            for (size_t k = 0; k < name.size(); ++k) {
                if (name[k] != '.') {
                    allDots = false;
                    break;
                }
            }
            if (name.empty() || allDots)
                continue;
            bool found = false;
            for (size_t b = 0; b < bounds.size(); ++b) {
                if (bounds[b].name == name) {
                    bounds[b].r1 = min(bounds[b].r1, r);
                    bounds[b].c1 = min(bounds[b].c1, (int)c);
                    bounds[b].r2 = max(bounds[b].r2, r);
                    bounds[b].c2 = max(bounds[b].c2, (int)c);
                    found = true;
                    break;
                }
            }
            if (!found) {
                Bounds bd;
                bd.name = name;
                bd.r1 = bd.r2 = r;
                bd.c1 = bd.c2 = (int)c;
                bounds.push_back(bd);
            }
        }
    }
    out.rows = rowCount;
    out.cols = maxCols;
    for (size_t b = 0; b < bounds.size(); ++b) {
        GridAreaRect rect;
        rect.row = bounds[b].r1;
        rect.col = bounds[b].c1;
        rect.rowSpan = bounds[b].r2 - bounds[b].r1 + 1;
        rect.colSpan = bounds[b].c2 - bounds[b].c1 + 1;
        out.names.push_back(bounds[b].name);
        out.rects.push_back(rect);
    }
    return out;
}

static bool gridPlacementIsAuto(const String& raw)
{
    string s = lowerStr(trimStr(toStd(raw)));
    return s.empty() || s == "auto" || s == "none" || s == "initial";
}

/* Resolve `grid-area: <name>` from the named matrix, or the 4-line form
 * `<row-start> / <col-start> / <row-end> / <col-end>`. Returns false when
 * nothing usable was declared (falls back to auto placement). */
static bool gridResolveArea(const String& raw, const GridAreas& areas,
                            int totalCols, int& rowStart, int& rowSpan,
                            int& colStart, int& colSpan)
{
    string s = lowerStr(trimStr(toStd(raw)));
    if (gridPlacementIsAuto(raw))
        return false;

    vector<string> parts;
    splitTopLevel(s, '/', parts);
    if (parts.size() == 1) {
        const GridAreaRect* rect = areas.find(trimStr(parts[0]));
        if (!rect)
            return false;
        rowStart = rect->row;
        rowSpan = rect->rowSpan;
        colStart = rect->col;
        colSpan = rect->colSpan;
        return true;
    }

    int r1 = -1, rs1 = 0, c1 = -1, cs1 = 0;
    int r2 = -1, rs2 = 0, c2 = -1, cs2 = 0;
    gridParseSide(parts[0], 64, r1, rs1);
    if (parts.size() > 1)
        gridParseSide(parts[1], totalCols, c1, cs1);
    if (parts.size() > 2)
        gridParseSide(parts[2], 64, r2, rs2);
    if (parts.size() > 3)
        gridParseSide(parts[3], totalCols, c2, cs2);

    if (rs1 > 0) {
        rowSpan = rs1;
        rowStart = r2 >= 0 ? r2 - rs1 : -1;
    } else if (r1 >= 0) {
        rowStart = r1;
        rowSpan = (r2 > r1) ? r2 - r1 : 1;
    } else if (rs2 > 0) {
        rowSpan = rs2;
    }

    if (cs1 > 0) {
        colSpan = cs1;
        colStart = c2 >= 0 ? c2 - cs1 : -1;
    } else if (c1 >= 0) {
        colStart = c1;
        colSpan = (c2 > c1) ? c2 - c1 : 1;
    } else if (cs2 > 0) {
        colSpan = cs2;
    }
    if (rowSpan < 1) rowSpan = 1;
    if (colSpan < 1) colSpan = 1;
    return rowStart >= 0 || colStart >= 0;
}

static bool gridPosFree(const vector<vector<unsigned char> >& occ, int row, int col,
                        int colSpan, int rowSpan, int n)
{
    for (int r = row; r < row + rowSpan; ++r) {
        if (r >= (int)occ.size())
            continue;
        for (int c = col; c < col + colSpan; ++c) {
            if (c < 0 || c >= n || occ[r][c])
                return false;
        }
    }
    return true;
}

static void gridMark(vector<vector<unsigned char> >& occ, int row, int col,
                     int colSpan, int rowSpan, int n)
{
    if (row + rowSpan > (int)occ.size())
        occ.resize(row + rowSpan, vector<unsigned char>(n, 0));
    for (int r = row; r < row + rowSpan; ++r)
        for (int c = col; c < col + colSpan; ++c)
            if (c >= 0 && c < n)
                occ[r][c] = 1;
}

static int gridSpanWidth(const vector<int>& widths, int start, int span, int gap)
{
    int w = 0;
    for (int c = start; c < start + span && c < (int)widths.size(); ++c)
        w += widths[c];
    if (span > 1)
        w += gap * (span - 1);
    return w;
}

static int gridColumnOffset(const vector<int>& widths, int col, int gap)
{
    int x = 0;
    for (int c = 0; c < col && c < (int)widths.size(); ++c)
        x += widths[c] + gap;
    return x;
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
    GridAreas areas = gridParseTemplateAreas(style()->gridTemplateAreas());
    vector<GridTrack> rowSpecs = parseTrackList(style()->gridTemplateRows(), style()->effectiveZoom()).tracks;
    if (rowSpecs.size() > 64)
        rowSpecs.resize(64);

    if (specs.empty()) {
        int defaultCols = areas.cols > 1 ? min(areas.cols, 64) : 1;
        for (int i = 0; i < defaultCols; ++i) {
            GridTrack t;
            t.kind = 1;
            t.fr = 1.0f;
            specs.push_back(t);
        }
    }
    n = (int)specs.size();

    m_layingOutChildren = true;

    int itemCount = (int)items.size();

    /* Placement pass: honour grid-column / grid-row (line numbers, negative
     * lines like 1 / -1, and `span N`) with row-major sparse auto-placement
     * for the remaining items. The old loop assumed i % n, which dumped
     * `grid-column: 1 / -1` cards into side-by-side single columns. */
    vector<GridPlacement> places(itemCount);
    vector<vector<unsigned char> > occ;
    int cursorRow = 0;
    int cursorCol = 0;
    int maxRow = 0;

    for (int i = 0; i < itemCount; ++i) {
        RenderObject* child = items[i];
        int cStart = -1, cSpan = 1, rStart = -1, rSpan = 1;
        gridResolveArea(child->style()->gridArea(), areas, n, rStart, rSpan, cStart, cSpan);
        if (!gridPlacementIsAuto(child->style()->gridColumn())) {
            cStart = -1;
            cSpan = 1;
            gridParsePlacement(child->style()->gridColumn(), n, cStart, cSpan);
        }
        if (!gridPlacementIsAuto(child->style()->gridRow())) {
            rStart = -1;
            rSpan = 1;
            gridParsePlacement(child->style()->gridRow(), 1000, rStart, rSpan);
        }
        if (rSpan > 64) rSpan = 64;
        if (rSpan < 1) rSpan = 1;

        GridPlacement p;
        p.colSpan = cSpan;
        p.rowSpan = rSpan;
        p.row = rStart;
        p.col = cStart;

        if (rStart >= 0) {
            if (cStart >= 0) {
                p.col = cStart;
            } else {
                int col = 0;
                while (col + cSpan <= n && !gridPosFree(occ, rStart, col, cSpan, rSpan, n))
                    ++col;
                if (col + cSpan > n) {
                    col = 0;
                    int row = rStart;
                    while (!gridPosFree(occ, row, col, cSpan, rSpan, n))
                        ++row;
                    p.row = row;
                }
                p.col = col;
            }
        } else if (cStart >= 0) {
            int col = cStart;
            if (col + cSpan > n)
                col = max(0, n - cSpan);
            int row = cursorRow;
            while (!gridPosFree(occ, row, col, cSpan, rSpan, n))
                ++row;
            p.row = row;
            p.col = col;
        } else {
            int row = cursorRow;
            int col = cursorCol;
            while (true) {
                if (col + cSpan > n) {
                    ++row;
                    col = 0;
                    continue;
                }
                if (gridPosFree(occ, row, col, cSpan, rSpan, n))
                    break;
                ++col;
            }
            p.row = row;
            p.col = col;
        }

        if (p.col < 0) p.col = 0;
        if (p.col >= n) p.col = n - 1;
        if (p.col + p.colSpan > n) p.colSpan = n - p.col;
        if (p.colSpan < 1) p.colSpan = 1;

        gridMark(occ, p.row, p.col, p.colSpan, p.rowSpan, n);
        if (p.row + p.rowSpan > maxRow)
            maxRow = p.row + p.rowSpan;
        places[i] = p;

        cursorRow = p.row;
        cursorCol = p.col + p.colSpan;
        if (cursorCol >= n) {
            cursorRow = p.row + 1;
            cursorCol = 0;
        }
    }

    int rows = maxRow > 0 ? maxRow : 1;
    if (areas.rows > rows)
        rows = areas.rows;
    if ((int)rowSpecs.size() > rows)
        rows = (int)rowSpecs.size();
    if (rows > 64)
        rows = 64;

    bool needsIntrinsic = false;
    for (int c = 0; c < n; ++c) {
        if (specs[c].kind == 2) {
            needsIntrinsic = true;
            break;
        }
    }

    /* Natural layout pass for intrinsic (max-content) tracks. */
    vector<int> intrinsicMax(n, 0);
    if (needsIntrinsic) {
        for (int i = 0; i < itemCount; ++i) {
            RenderObject* child = items[i];
            child->setOverrideSize(-1);
            child->setGridHeightOverride(-1);
            child->setNeedsLayout(true, false);
            child->setChildNeedsLayout(true, false);
            child->layoutIfNeeded();
        }
        for (int i = 0; i < itemCount; ++i) {
            int pref = items[i]->maxPrefWidth() + items[i]->marginLeft() + items[i]->marginRight();
            int col = places[i].col;
            int span = places[i].colSpan;
            int per = span > 1 ? (pref + span - 1) / span : pref;
            for (int c = col; c < col + span && c < n; ++c)
                if (per > intrinsicMax[c])
                    intrinsicMax[c] = per;
        }
    }

    /* Column sizing: fixed and intrinsic tracks take their widths; flexible
     * minmax(min, fr) tracks share the remaining space by fr, but a track's
     * min is a floor only (not subtracted from the free pool before the fr
     * share - that made minmax(0,1.45fr) 289px and minmax(250px,1fr) 449px). */
    vector<int> widths(n, 0);
    vector<unsigned char> active(n, 0);
    int occupiedFixed = 0;
    double frTotal = 0.0;
    for (int c = 0; c < n; ++c) {
        const GridTrack& t = specs[c];
        if (t.kind == 0) {
            widths[c] = max(0, t.px);
            occupiedFixed += widths[c];
        } else if (t.kind == 2) {
            widths[c] = max(0, intrinsicMax[c]);
            occupiedFixed += widths[c];
        } else {
            widths[c] = max(0, t.px);
            active[c] = 1;
            frTotal += max(0.0f, t.fr);
        }
    }

    int gapTotal = columnGap * (n - 1);
    int remainingFlex = innerWidth - gapTotal - occupiedFixed;
    double frRemain = frTotal;
    for (int guard = 0; guard <= n && frRemain > 0.0 && remainingFlex > 0; ++guard) {
        double unit = (double)remainingFlex / frRemain;
        bool clamped = false;
        for (int c = 0; c < n; ++c) {
            if (!active[c])
                continue;
            if ((double)specs[c].px > unit * max(0.0f, specs[c].fr)) {
                widths[c] = max(0, specs[c].px);
                remainingFlex -= widths[c];
                frRemain -= max(0.0f, specs[c].fr);
                active[c] = 0;
                clamped = true;
            }
        }
        if (clamped)
            continue;
        int lastFlex = -1;
        for (int c = 0; c < n; ++c)
            if (active[c])
                lastFlex = c;
        if (lastFlex < 0)
            break;
        int distributed = 0;
        for (int c = 0; c < n; ++c) {
            if (!active[c])
                continue;
            int w;
            if (c == lastFlex) {
                w = remainingFlex - distributed;
            } else {
                w = (int)(unit * max(0.0f, specs[c].fr) + 0.5);
            }
            if (w < specs[c].px)
                w = specs[c].px;
            if (w < 0)
                w = 0;
            widths[c] = w;
            distributed += w;
        }
        break;
    }

    int autoRowPx = 0;
    ParsedGrid autoRows = parseTrackList(style()->gridAutoRows(), style()->effectiveZoom());
    if (!autoRows.tracks.empty() && autoRows.tracks[0].kind == 0 && autoRows.tracks[0].px > 0)
        autoRowPx = autoRows.tracks[0].px;

    vector<int> rowH(rows, 0);
    bool definiteHeight = innerHeight > 0;
    int totalRowsHeight = 0;

    if (definiteHeight && rows == 1 && rowSpecs.empty()) {
        rowH[0] = innerHeight;
        totalRowsHeight = innerHeight;
    } else {
        vector<int> contentH(rows, 0);
        for (int i = 0; i < itemCount; ++i) {
            RenderObject* child = items[i];
            int col = places[i].col;
            int span = places[i].colSpan;
            int row = places[i].row;
            bool childDirty = child->needsLayout();
            int cellW = -1;
            if (child->style()->width().isIntrinsicOrAuto()) {
                cellW = gridSpanWidth(widths, col, span, columnGap)
                        - child->marginLeft() - child->marginRight();
                if (cellW < 0) cellW = 0;
            }
            if (!childDirty && (cellW < 0 || child->width() == cellW)) {
                /* already laid out at this cell width */
            } else {
                child->setOverrideSize(-1);
                child->setGridHeightOverride(-1);
                if (cellW >= 0)
                    child->setOverrideSize(cellW);
                child->setNeedsLayout(true, false);
                child->setChildNeedsLayout(true, false);
                child->layoutIfNeeded();
            }
            int h = child->height() + child->marginTop() + child->marginBottom();
            if (places[i].rowSpan > 1) {
                int each = (h + places[i].rowSpan - 1) / places[i].rowSpan;
                for (int r = row; r < row + places[i].rowSpan && r < rows; ++r)
                    if (each > contentH[r])
                        contentH[r] = each;
            } else if (row < rows && h > contentH[row]) {
                contentH[row] = h;
            }
        }

        int totalGaps = rowGap * (rows - 1);
        vector<unsigned char> isAuto(rows, 0);
        vector<unsigned char> isFr(rows, 0);
        vector<int> frMin(rows, 0);
        int occupied = totalGaps;
        double rowFrTotal = 0.0;
        for (int r = 0; r < rows; ++r) {
            if (r < (int)rowSpecs.size()) {
                const GridTrack& t = rowSpecs[r];
                if (t.kind == 0) {
                    rowH[r] = max(0, t.px);
                    occupied += rowH[r];
                } else if (t.kind == 1) {
                    isFr[r] = 1;
                    frMin[r] = max(0, t.px);
                    rowH[r] = frMin[r];
                    rowFrTotal += max(0.0f, t.fr);
                } else {
                    isAuto[r] = 1;
                    rowH[r] = contentH[r];
                    occupied += rowH[r];
                }
            } else {
                int h = contentH[r];
                if (autoRowPx > 0 && h < autoRowPx)
                    h = autoRowPx;
                rowH[r] = h;
                isAuto[r] = 1;
                occupied += h;
            }
        }

        if (rowFrTotal > 0.0) {
            if (definiteHeight) {
                int rem = innerHeight - occupied;
                if (rem < 0)
                    rem = 0;
                vector<unsigned char> active(rows, 0);
                double frRemain = rowFrTotal;
                for (int r = 0; r < rows; ++r)
                    if (isFr[r] && rowSpecs[r].fr > 0.0f)
                        active[r] = 1;
                for (int guard = 0; guard <= rows && frRemain > 0.0; ++guard) {
                    double unit = (double)rem / frRemain;
                    bool clamped = false;
                    for (int r = 0; r < rows; ++r) {
                        if (!active[r])
                            continue;
                        double share = unit * max(0.0f, rowSpecs[r].fr);
                        if ((double)frMin[r] > share) {
                            rowH[r] = frMin[r];
                            rem -= rowH[r];
                            frRemain -= max(0.0f, rowSpecs[r].fr);
                            active[r] = 0;
                            clamped = true;
                        }
                    }
                    if (clamped)
                        continue;
                    int lastFr = -1;
                    for (int r = 0; r < rows; ++r)
                        if (active[r])
                            lastFr = r;
                    if (lastFr < 0)
                        break;
                    int distributed = 0;
                    for (int r = 0; r < rows; ++r) {
                        if (!active[r])
                            continue;
                        int h;
                        if (r == lastFr)
                            h = rem - distributed;
                        else
                            h = (int)(unit * max(0.0f, rowSpecs[r].fr) + 0.5);
                        if (h < frMin[r])
                            h = frMin[r];
                        if (h < 0)
                            h = 0;
                        rowH[r] = h;
                        distributed += h;
                    }
                    break;
                }
            } else {
                for (int r = 0; r < rows; ++r)
                    if (isFr[r])
                        rowH[r] = max(contentH[r], frMin[r]);
            }
        } else if (definiteHeight) {
            int sum = totalGaps;
            int autoCount = 0;
            for (int r = 0; r < rows; ++r) {
                sum += rowH[r];
                if (isAuto[r])
                    ++autoCount;
            }
            if (sum < innerHeight && autoCount > 0) {
                int extra = innerHeight - sum;
                int each = extra / autoCount;
                int seen = 0;
                for (int r = 0; r < rows; ++r) {
                    if (!isAuto[r])
                        continue;
                    ++seen;
                    rowH[r] += (seen == autoCount) ? (extra - each * (autoCount - 1)) : each;
                }
            }
        }

        totalRowsHeight = totalGaps;
        for (int r = 0; r < rows; ++r)
            totalRowsHeight += rowH[r];
    }

    int align = style()->boxAlign();
    vector<int> rowTop(rows, contentTop);
    int yAcc = contentTop;
    for (int r = 0; r < rows; ++r) {
        rowTop[r] = yAcc;
        yAcc += rowH[r] + rowGap;
    }

    for (int i = 0; i < itemCount; ++i) {
        RenderObject* child = items[i];
        int col = places[i].col;
        int span = places[i].colSpan;
        int row = places[i].row;
        if (row >= rows)
            row = rows - 1;

        int x = contentLeft + gridColumnOffset(widths, col, columnGap);
        int cellW = -1;
        if (child->style()->width().isIntrinsicOrAuto()) {
            cellW = gridSpanWidth(widths, col, span, columnGap)
                    - child->marginLeft() - child->marginRight();
            if (cellW < 0) cellW = 0;
        }

        int areaH = 0;
        for (int r = row; r < row + places[i].rowSpan && r < rows; ++r) {
            if (r > row)
                areaH += rowGap;
            areaH += rowH[r];
        }
        int stretchH = areaH - child->marginTop() - child->marginBottom();
        int desiredH = -1;
        if (align == BSTRETCH && child->style()->height().isAuto() && stretchH > 0)
            desiredH = stretchH;

        bool childDirty = child->needsLayout();
        bool widthChanged = cellW >= 0 && child->width() != cellW;
        bool heightChanged = desiredH >= 0 && child->height() != desiredH;
        if (childDirty || widthChanged || heightChanged) {
            child->setOverrideSize(-1);
            child->setGridHeightOverride(-1);
            if (cellW >= 0)
                child->setOverrideSize(cellW);
            if (desiredH >= 0)
                child->setGridHeightOverride(desiredH);
            child->setNeedsLayout(true, false);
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
            py = rowTop[row] + child->marginTop() + max(0, (areaH - itemH) / 2);
        else if (align == BEND)
            py = rowTop[row] + areaH - child->marginBottom() - child->height();
        else
            py = rowTop[row] + child->marginTop();

        placeChild(child, px, py);

        if (px < m_overflowLeft)
            m_overflowLeft = px;
        if (py < m_overflowTop)
            m_overflowTop = py;
        if (px + child->width() > m_overflowWidth)
            m_overflowWidth = px + child->width();
        if (py + child->height() > m_overflowHeight)
            m_overflowHeight = py + child->height();

        child->setOverrideSize(-1);
        child->setGridHeightOverride(-1);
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
