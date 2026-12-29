/*
 * This file is part of the DOM implementation for KDE.
 *
 * Copyright (C) 2003 Lars Knoll (knoll@kde.org)
 * Copyright (C) 2005 Allan Sandfeld Jensen (kde@carewolf.com)
 * Copyright (C) 2004, 2005, 2006, 2007 Apple Inc. All rights reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public License
 * along with this library; see the file COPYING.LIB.  If not, write to
 * the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 */

#include "config.h"
#include "CSSParser.h"

#include "Length.h"
#include "CSSBorderImageValue.h"
#include "CSSCharsetRule.h"
#include "CSSCursorImageValue.h"
#include "CSSHelper.h"
#include "SystemTime.h"
#include "CSSImageValue.h"
#include "CSSGradientValue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <vector>
#include <utility>
#include "CSSFontFaceRule.h"
#include "CSSFontFaceSrcValue.h"
#include "CSSImportRule.h"
#include "CSSInheritedValue.h"
#include "CSSInitialValue.h"
#include "CSSMediaRule.h"
#include "CSSMutableStyleDeclaration.h"
#include "CSSPageRule.h"
#include "CSSPrimitiveValue.h"
#include "StyleList.h"
#include "CSSProperty.h"
#include "StyleCustomPropertyData.h"
#include "CSSPropertyNames.h"
#include "CSSQuirkPrimitiveValue.h"
#include "CSSRuleList.h"
#include "CSSSelector.h"
#include "CSSStyleRule.h"
#include "CSSStyleSheet.h"
#include "CSSTransformValue.h"
#include "CSSValueKeywords.h"
#include "CSSValueList.h"
#include "Counter.h"
#include "DashboardRegion.h"
#include "Document.h"
#include "FrameView.h"
#include "FontFamilyValue.h"
#include "FontValue.h"
#include "KURL.h"
#include "MediaList.h"
#include "MediaQueryExp.h"
#include "Pair.h"
#include "ShadowValue.h"

#define YYDEBUG 0

#if YYDEBUG > 0
extern int cssyydebug;
#endif

extern int cssyyparse(void* parser);

using namespace std;
using namespace WTF;

namespace WebCore {

ValueList::~ValueList()
{
     size_t numValues = m_values.size();
     for (size_t i = 0; i < numValues; i++)
         if (m_values[i].unit == Value::QFunction)
             delete m_values[i].function;
}

namespace {
    class ShorthandScope {
    public:
        ShorthandScope(CSSParser* parser, int propId) : m_parser(parser)
        {
            if (!(m_parser->m_inParseShorthand++))
                m_parser->m_currentShorthand = propId;
        }
        ~ShorthandScope()
        {
            if (!(--m_parser->m_inParseShorthand))
                m_parser->m_currentShorthand = 0;
        }

    private:
        CSSParser* m_parser;
    };
}

CSSParser* CSSParser::currentParser = 0;

CSSParser::CSSParser(bool strictParsing)
    : m_valueDocument(0)
    , m_valueFontPx(0)
    , m_valueRootFontPx(0)
    , m_floatingMediaQuery(0)
    , m_floatingMediaQueryExp(0)
    , m_floatingMediaQueryExpList(0)
{
#ifdef CSS_DEBUG
    kdDebug(6080) << "CSSParser::CSSParser this=" << this << endl;
#endif
    strict = strictParsing;
    m_rejectSvgBackground = false;

    parsedProperties = (CSSProperty **)fastMalloc(32 * sizeof(CSSProperty *));
    numParsedProperties = 0;
    maxParsedProperties = 32;

    data = 0;
    valueList = 0;
    id = 0;
    important = false;
    m_inParseShorthand = 0;
    m_currentShorthand = 0;
    m_implicitShorthand = false;

    defaultNamespace = starAtom;
    
    yy_start = 1;

#if YYDEBUG > 0
    cssyydebug = 1;
#endif

    m_floatingSelectors = new HashSet<CSSSelector*>;
    m_floatingValueLists = new HashSet<ValueList*>;
    m_floatingFunctions = new HashSet<Function*>;
}

CSSParser::~CSSParser()
{
    clearProperties();
    fastFree(parsedProperties);

    delete valueList;

    fastFree(data);

    if (m_floatingMediaQueryExpList) {
        deleteAllValues(*m_floatingMediaQueryExpList);
        delete m_floatingMediaQueryExpList;
    }
    delete m_floatingMediaQueryExp;
    delete m_floatingMediaQuery;
    deleteAllValues(*m_floatingSelectors);
    deleteAllValues(*m_floatingValueLists);
    deleteAllValues(*m_floatingFunctions);

    delete m_floatingSelectors;
    delete m_floatingValueLists;
    delete m_floatingFunctions;
}

void ParseString::lower()
{
    // Fast case for all-ASCII.
    UChar ored = 0;
    for (int i = 0; i < length; i++)
        ored |= characters[i];
    if (ored & ~0x7F)
        for (int i = 0; i < length; i++)
            characters[i] = Unicode::toLower(characters[i]);
    else
        for (int i = 0; i < length; i++)
            characters[i] = toASCIILower(characters[i]);
}

void CSSParser::setupParser(const char* prefix, const String& string, const char* suffix)
{
    int length = string.length() + strlen(prefix) + strlen(suffix) + 2;

    if (data)
        fastFree(data);
    
    data = static_cast<UChar*>(fastMalloc(length * sizeof(UChar)));
    for (unsigned i = 0; i < strlen(prefix); i++)
        data[i] = prefix[i];
    
    memcpy(data + strlen(prefix), string.characters(), string.length() * sizeof(UChar));

    unsigned start = strlen(prefix) + string.length();
    unsigned end = start + strlen(suffix);
    for (unsigned i = start; i < end; i++)
        data[i] = suffix[i - start];

    data[length - 1] = 0;
    data[length - 2] = 0;

    yy_hold_char = 0;
    yyleng = 0;
    yytext = yy_c_buf_p = data;
    yy_hold_char = *yy_c_buf_p;
}

/* declared in CSSParser.h (public: the custom property API stores the same canonical form) */
static String rewriteBareMediaQueries(const String& css);
static String rewriteMediaQueryRem(const String& css, double initialFontPx);
static double initialMediaFontPx();
static String rewriteIsWhereSelectors(const String& css);
static String rewriteNthSelectors(const String& css, Document* doc);
static String rewriteShadowScopedSelectors(const String& css, int shadowScope);static String rewriteWebkitScrollbarRules(const String& css);
static String foldCalcConstants(const String& css, double emPx = 0, double remPx = 0);
static String substituteCalcVariables(const String& css);
/* color-mix(in srgb, ...) -> rgba(...), or a deferred template when a var()
 * inside needs the element's custom properties. */
static String rewriteColorMix(const String& css, bool valueOnly, Document* doc);
static String trimCopy(const String& text);

/* ---------------------------------------------------------------------------
 * calc() constant folding
 *
 * The 2008 CSS grammar has no `calc()` production, so any declaration whose
 * value is a calc() expression is dropped. Modern sites (DeepSeek in
 * particular) use calc() heavily - e.g. the form-item feedback bar gets
 * `min-height: var(--dsl-form-item-feedback-min-height)` where that variable
 * is `calc(18px + 4px)`. Folding a calc() whose operands are all absolute
 * lengths (or plain numbers) into a single value at *text* level is enough to
 * make those declarations parse, without touching the grammar or Length.
 *
 * Expressions involving %, vw/vh, em/rem, env(), or unexpanded var() cannot
 * be folded at this stage; they are left byte-for-byte unchanged, so the
 * behaviour is exactly what it was before (the declaration is dropped).
 * Declarations that contain var() are revisited through parseValue() after
 * CSSStyleSelector::expandVariables(), so `calc(var(--x) + 4px)` is folded
 * as soon as --x resolves to a length.
 * ------------------------------------------------------------------------- */
namespace {

struct CalcValue {
    double number;   /* px part, or the dimensionless value when !isLength */
    bool isLength;   /* px/percent-type absolute length vs. a plain number */
    double percent;  /* percentage part (only meaningful when isLength) */

    CalcValue() : number(0), isLength(false), percent(0) {}
};

class CalcEvaluator {
public:
    /* mPx/
emPx are the element's font size (0 when unknown, which makes
     * font-relative units unfoldable and keeps the old behaviour). x/ch`r
     * are approximated as half an em — the engine has no x-height/zero-width
     * metrics in the style layer. */
    CalcEvaluator(const char* begin, const char* end, double emPx = 0, double remPx = 0)
        : m_p(begin), m_end(end), m_ok(true), m_emPx(emPx), m_remPx(remPx) {}

    bool evaluate(CalcValue& out)
    {
        skipSpace();
        out = parseSum();
        skipSpace();
        /* Pure numbers fold too: custom properties use them as multipliers
         * (`--count: calc(var(--n) - 1)`), and the caller appends "px" only
         * for length results. */
        return m_ok && m_p == m_end;
    }

private:
    const char* m_p;
    const char* m_end;
    bool m_ok;
    double m_emPx;
    double m_remPx;

    void skipSpace()
    {
        while (m_p < m_end && (*m_p == ' ' || *m_p == '\t' || *m_p == '\n' || *m_p == '\r'))
            ++m_p;
    }

    double unitToPx(const char* u, int len) const
    {
        struct { const char* name; double factor; } units[] = {
            { "px", 1.0 },
            { "pt", 96.0 / 72.0 },
            { "pc", 16.0 },
            { "in", 96.0 },
            { "cm", 96.0 / 2.54 },
            { "mm", 96.0 / 25.4 },
            { "q",  96.0 / 101.6 }
        };

        for (unsigned i = 0; i < sizeof(units) / sizeof(units[0]); ++i)
            if ((int)strlen(units[i].name) == len && !strncmp(u, units[i].name, len))
                return units[i].factor;

        /* Font-relative units resolve only when the caller supplied a size. */
        if (len == 2 && !strncmp(u, "em", 2))
            return m_emPx > 0 ? m_emPx : -1.0;
        if (len == 3 && !strncmp(u, "rem", 3))
            return (m_remPx > 0 ? m_remPx : m_emPx) > 0 ? (m_remPx > 0 ? m_remPx : m_emPx) : -1.0;
        if ((len == 2 && !strncmp(u, "ex", 2)) || (len == 2 && !strncmp(u, "ch", 2)))
            return m_emPx > 0 ? m_emPx * 0.5 : -1.0;

        return -1.0;   /* unknown unit -> cannot fold */
    }

    CalcValue parseSum()
    {
        CalcValue v = parseProduct();
        while (m_ok) {
            skipSpace();
            if (m_p >= m_end || (*m_p != '+' && *m_p != '-'))
                break;
            char op = *m_p++;
            CalcValue r = parseProduct();
            if (!m_ok || v.isLength != r.isLength) { m_ok = false; break; }
            if (op == '+') {
                v.number += r.number;
                v.percent += r.percent;
            } else {
                v.number -= r.number;
                v.percent -= r.percent;
            }
        }
        return v;
    }

    CalcValue parseProduct()
    {
        CalcValue v = parseUnary();
        while (m_ok) {
            skipSpace();
            if (m_p >= m_end || (*m_p != '*' && *m_p != '/'))
                break;
            char op = *m_p++;
            CalcValue r = parseUnary();
            if (!m_ok) break;
            if (op == '/') {
                if (r.isLength || r.number == 0.0) { m_ok = false; break; }
                v.number /= r.number;
                v.percent /= r.number;
            } else {
                /* number * length is allowed; length * length is not. */
                if (v.isLength && r.isLength) { m_ok = false; break; }
                v.number *= r.number;
                v.percent *= r.number;
                v.isLength = v.isLength || r.isLength;
            }
        }
        return v;
    }

    CalcValue parseUnary()
    {
        skipSpace();
        bool negative = false;
        while (m_ok && m_p < m_end && (*m_p == '+' || *m_p == '-')) {
            if (*m_p == '-') negative = !negative;
            ++m_p;
            skipSpace();
        }

        CalcValue v;
        if (m_p < m_end && *m_p == '(') {
            ++m_p;
            v = parseSum();
            skipSpace();
            if (m_p >= m_end || *m_p != ')') m_ok = false;
            else ++m_p;
        } else {
            v = parseAtom();
        }

        if (negative) {
            v.number = -v.number;
            v.percent = -v.percent;
        }
        return v;
    }

    CalcValue parseAtom()
    {
        CalcValue v;
        const char* start = m_p;

        /* calc()/min()/max()/clamp() nest inside each other (and inside
         * calc()); a function-call atom is evaluated like any other term. */
        if (m_p < m_end && ((*m_p >= 'a' && *m_p <= 'z') || (*m_p >= 'A' && *m_p <= 'Z')))
            return parseFunction();

        if (m_p < m_end && (*m_p == '.' || (*m_p >= '0' && *m_p <= '9'))) {
            /* `e`/`E` belongs to the number only as an exponent (1e3); eating it
             * unconditionally made `1em` scan as "1e" + "m", strtod stopped at
             * the dangling 'e' and the whole calc() was rejected — which is why
             * em/ex inside calc() never folded. */
            while (m_p < m_end) {
                if ((*m_p >= '0' && *m_p <= '9') || *m_p == '.')
                    ++m_p;
                else if ((*m_p == 'e' || *m_p == 'E') && m_p + 1 < m_end
                         && ((m_p[1] >= '0' && m_p[1] <= '9')
                             || ((m_p[1] == '+' || m_p[1] == '-') && m_p + 2 < m_end
                                 && m_p[2] >= '0' && m_p[2] <= '9')))
                    ++m_p;
                else
                    break;
            }
            char buf[64];
            int len = (int)(m_p - start);
            if (len > 63) len = 63;
            memcpy(buf, start, len);
            buf[len] = 0;
            char* endp = 0;
            v.number = strtod(buf, &endp);
            if (!endp || *endp) { m_ok = false; return v; }
        } else {
            m_ok = false;   /* ident, var(), env(), ... -> cannot fold */
            return v;
        }

        const char* unitStart = m_p;
        while (m_p < m_end && ((*m_p >= 'a' && *m_p <= 'z') || (*m_p >= 'A' && *m_p <= 'Z') || *m_p == '%'))
            ++m_p;

        if (m_p > unitStart) {
            /* `%` cannot be folded to px, but carrying it separately lets the
             * caller emit calc(<pct>% + <px>px), which the parser understands. */
            if (m_p - unitStart == 1 && unitStart[0] == '%') {
                v.percent = v.number;
                v.number = 0;
                v.isLength = true;
                return v;
            }
            double factor = unitToPx(unitStart, (int)(m_p - unitStart));
            if (factor < 0) { m_ok = false; return v; }
            v.number *= factor;
            v.isLength = true;
        }
        return v;
    }

    /* calc(), min(), max(), clamp(): the modern CSS math functions. Arguments
     * are comma separated sums; every argument must have the same kind and no
     * percentage part (a min() over percentages depends on the containing
     * block, which this text-level folder cannot know). */
    CalcValue parseFunction()
    {
        const char* nameStart = m_p;

        while (m_p < m_end && ((*m_p >= 'a' && *m_p <= 'z') || (*m_p >= 'A' && *m_p <= 'Z') || *m_p == '-'))
            ++m_p;

        int nameLen = (int)(m_p - nameStart);

        if (m_p >= m_end || *m_p != '(') { m_ok = false; return CalcValue(); }
        ++m_p;

        CalcValue args[4];
        int argCount = 0;

        for (;;) {
            skipSpace();
            if (argCount >= 4) { m_ok = false; return CalcValue(); }
            args[argCount++] = parseSum();
            if (!m_ok) return CalcValue();
            skipSpace();
            if (m_p < m_end && *m_p == ',') { ++m_p; continue; }
            break;
        }

        if (m_p >= m_end || *m_p != ')') { m_ok = false; return CalcValue(); }
        ++m_p;

        bool isCalc = (nameLen == 4 && !strncasecmp(nameStart, "calc", 4));
        bool isMin = (nameLen == 3 && !strncasecmp(nameStart, "min", 3));
        bool isMax = (nameLen == 3 && !strncasecmp(nameStart, "max", 3));
        bool isClamp = (nameLen == 5 && !strncasecmp(nameStart, "clamp", 5));

        if (isCalc) {
            if (argCount != 1) { m_ok = false; return CalcValue(); }
            return args[0];
        }

        if (!isMin && !isMax && !isClamp) { m_ok = false; return CalcValue(); }

        if (isClamp && argCount != 3) { m_ok = false; return CalcValue(); }
        if ((isMin || isMax) && argCount < 1) { m_ok = false; return CalcValue(); }

        for (int a = 0; a < argCount; ++a) {
            if (args[a].isLength != args[0].isLength || args[a].percent != 0.0) {
                m_ok = false;
                return CalcValue();
            }
        }

        if (isClamp) {
            if (args[1].number < args[0].number) return args[0];
            if (args[1].number > args[2].number) return args[2];
            return args[1];
        }

        CalcValue best = args[0];

        for (int a = 1; a < argCount; ++a) {
            if (isMin ? (args[a].number < best.number) : (args[a].number > best.number))
                best = args[a];
        }

        return best;
    }
};

}   // namespace

/* ---------------------------------------------------------------------------
 * Static substitution of simple custom properties inside calc()
 *
 * A custom property whose value is itself `calc(var(--token) + 4px)` cannot
 * survive this 2008 grammar: valueText() serialises the calc() function's
 * arguments as empty (the parser takes its `error` production), so the stored
 * raw value becomes literally `calc()` and expanding var() later produces
 * nothing. DeepSeek's form-item feedback bar is exactly this case:
 *   --dsl-form-item-feedback-min-height: calc(var(--dsw-font-xxs-12-line-height) + 4px)
 *
 * Design tokens like --dsw-font-xxs-12-line-height are defined once as a plain
 * length. Before the sheet is parsed we collect those simple definitions and
 * substitute them *only inside calc() expressions*, turning the expression
 * into a constant one that foldCalcConstants() can then collapse. Ordinary
 * var() references outside calc() are untouched and still go through the
 * per-element custom-property cascade (R39).
 *
 * Known limitation: if a token is overridden on a specific element, the
 * substituted value is the sheet-level one. This only affects calc() values
 * stored in custom properties, which real design systems define once at :root.
 * ------------------------------------------------------------------------- */
static String substituteCalcVariables(const String& css)
{
    if (!css.contains("calc(") || !css.contains("var("))
        return css;

    const UChar* text = css.characters();
    unsigned length = css.length();

    /* Collect `--name: <plain length/number>` definitions. */
    std::vector<std::pair<String, String> > constants;
    unsigned i = 0;
    while (i < length) {
        if (text[i] == '-' && i + 2 < length && text[i+1] == '-' &&
            (i == 0 || text[i-1] == '{' || text[i-1] == ';' || text[i-1] == ' ' ||
             text[i-1] == '\n' || text[i-1] == '\t')) {
            unsigned nameStart = i;
            unsigned j = i + 2;
            while (j < length && (isalnum(text[j]) || text[j] == '-' || text[j] == '_'))
                ++j;
            unsigned k = j;
            while (k < length && (text[k] == ' ' || text[k] == '\t')) ++k;
            if (k < length && text[k] == ':') {
                ++k;
                while (k < length && (text[k] == ' ' || text[k] == '\t')) ++k;
                unsigned valueStart = k;
                while (k < length && text[k] != ';' && text[k] != '}' && text[k] != '\n') ++k;
                /* Accept only a plain number or absolute length (no var/calc/%/
                 * em/rem/vw/vh - those cannot be folded to a single px value). */
                bool plain = true;
                for (unsigned m = valueStart; m < k; ++m) {
                    UChar c = text[m];
                    if (c == '.' || (c >= '0' && c <= '9') || c == '-' || c == '+') continue;
                    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) continue;
                    plain = false; break;
                }
                if (plain && k > valueStart) {
                    String name(text + nameStart, j - nameStart);
                    String value(text + valueStart, k - valueStart);
                    /* Whether the unit is one CalcEvaluator can fold is decided
                     * by the evaluator itself; here we only require a token that
                     * cannot itself be a var()/calc()/list. */
                    if (!value.contains("var(") && !value.contains("calc("))
                        constants.push_back(std::make_pair(name, value));
                }
            }
        }
        ++i;
    }

    if (constants.empty())
        return css;

    /* Substitute var(--name) inside every calc(...) expression. */
    std::vector<UChar> out;
    out.reserve(length);
    i = 0;
    bool changed = false;
    while (i < length) {
        if (i + 5 <= length && text[i] == 'c' && text[i+1] == 'a' &&
            text[i+2] == 'l' && text[i+3] == 'c' && text[i+4] == '(') {
            unsigned j = i + 5;
            int depth = 1;
            while (j < length && depth) {
                if (text[j] == '(') ++depth;
                else if (text[j] == ')') --depth;
                ++j;
            }
            if (depth == 0) {
                /* Copy the expression, replacing var(--name) with the constant. */
                unsigned p = i + 5;
                unsigned end = j - 1;
                out.insert(out.end(), text + i, text + i + 5);   /* "calc(" */
                while (p < end) {
                    if (p + 4 <= end && text[p] == 'v' && text[p+1] == 'a' &&
                        text[p+2] == 'r' && text[p+3] == '(') {
                        unsigned q = p + 4;
                        int d2 = 1;
                        while (q < end && d2) {
                            if (text[q] == '(') ++d2;
                            else if (text[q] == ')') --d2;
                            ++q;
                        }
                        if (d2 == 0 && q > p + 6 && text[p+4] == '-' && text[p+5] == '-') {
                            String ref(text + p + 4, q - 1 - (p + 4));
                            String replacement;
                            for (unsigned c = 0; c < constants.size(); ++c)
                                if (constants[c].first == ref) { replacement = constants[c].second; break; }
                            if (!replacement.isEmpty()) {
                                const UChar* rc = replacement.characters();
                                out.insert(out.end(), rc, rc + replacement.length());
                                changed = true;
                                p = q;
                                continue;
                            }
                        }
                        /* Unknown var: keep it verbatim. */
                        out.insert(out.end(), text + p, text + q);
                        p = q;
                        continue;
                    }
                    out.push_back(text[p]);
                    ++p;
                }
                out.push_back(')');
                i = j;
                continue;
            }
        }
        out.push_back(text[i]);
        ++i;
    }

    if (!changed)
        return css;
    return String(&out[0], (unsigned)out.size());
}

/* Length of the math-function name at chars[i] (calc/min/max/clamp) when it is
 * followed by '(', or 0. The name must be a whole function token: the previous
 * character may not be an identifier character (so `xmin(` is not a match). */
static unsigned mathFunctionNameAt(const UChar* chars, unsigned len, unsigned i)
{
    static const char* const names[] = { "calc", "min", "max", "clamp" };

    if (i > 0) {
        UChar prev = chars[i - 1];

        if ((prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z')
            || (prev >= '0' && prev <= '9') || prev == '-' || prev == '_')
            return 0;
    }

    for (unsigned n = 0; n < sizeof(names) / sizeof(names[0]); ++n) {
        unsigned nameLen = (unsigned)strlen(names[n]);

        if (i + nameLen >= len || chars[i + nameLen] != '(')
            continue;

        bool match = true;

        for (unsigned c = 0; c < nameLen; ++c) {
            if (toASCIILower(chars[i + c]) != (UChar)names[n][c]) {
                match = false;
                break;
            }
        }

        if (match)
            return nameLen;
    }

    return 0;
}

/* Replace every foldable calc()/min()/max()/clamp() in `css` with its computed
 * value. The returned string has the same length only when nothing was folded. */
static String foldCalcConstants(const String& css, double emPx, double remPx)
{
    if (!css.contains("calc(") && !css.contains("min(") && !css.contains("max(")
        && !css.contains("clamp("))
        return css;

    std::vector<UChar> out;
    out.reserve(css.length());
    const UChar* chars = css.characters();
    unsigned len = css.length();
    unsigned i = 0;
    bool changed = false;

    while (i < len) {
        /* Strings and url() are values, not expressions: copy them verbatim so
         * a `content:"calc(1px)"` is not rewritten. */
        if (chars[i] == '"' || chars[i] == '\'') {
            UChar quote = chars[i];

            out.push_back(chars[i++]);

            while (i < len) {
                UChar c = chars[i];

                out.push_back(c);
                ++i;

                if (c == (UChar)92 && i < len) {
                    out.push_back(chars[i++]);
                } else if (c == quote) {
                    break;
                }
            }
            continue;
        }

        if ((chars[i] == 'u' || chars[i] == 'U') && i + 3 < len
            && toASCIILower(chars[i + 1]) == 'r' && toASCIILower(chars[i + 2]) == 'l'
            && chars[i + 3] == '(') {
            int parens = 0;

            while (i < len) {
                UChar c = chars[i];

                out.push_back(c);
                ++i;

                if (c == '(') ++parens;
                else if (c == ')' && --parens == 0) break;
            }
            continue;
        }

        unsigned fnNameLen = mathFunctionNameAt(chars, len, i);

        if (fnNameLen) {
            /* The evaluator takes the whole function call (min(a,b)), so
             * nested functions and the comma argument list are parsed there. */
            unsigned exprStart = i;
            unsigned j = i + fnNameLen + 1;
            int depth = 1;
            while (j < len && depth) {
                if (chars[j] == '(') ++depth;
                else if (chars[j] == ')') --depth;
                ++j;
            }
            if (depth == 0) {
                /* Convert the expression (ASCII by definition) to a char buffer. */
                std::vector<char> expr(j - exprStart + 1);
                for (unsigned k = exprStart; k < j; ++k)
                    expr[k - exprStart] = (char)chars[k];
                expr[j - exprStart] = 0;

                CalcValue result;
                CalcEvaluator ev(&expr[0], &expr[0] + strlen(&expr[0]), emPx, remPx);
                if (ev.evaluate(result)) {
                    /* Six decimals are plenty for a pixel length; trailing
                     * zeroes are trimmed so `18px + 4px` becomes exactly `22px`. */
                    auto appendNumber = [&out](double n, const char* unit) {
                        char buf[64];
                        snprintf(buf, sizeof(buf), "%.6f", n);
                        char* dot = strchr(buf, '.');
                        if (dot) {
                            char* e = buf + strlen(buf) - 1;
                            while (e > dot && *e == '0') *e-- = 0;
                            if (*e == '.') *e = 0;
                        }
                        for (const char* p = buf; *p; ++p) out.push_back((UChar)*p);
                        if (unit)
                            for (const char* p = unit; *p; ++p) out.push_back((UChar)*p);
                    };

                    if (result.percent != 0.0) {
                        /* calc(100% - 24px) cannot become a single px value.
                         * The 2008 grammar cannot parse calc() at all (expr has
                         * no '+'/'-' operators, so the declaration would be
                         * dropped before parseValue runs), but a dimension
                         * token is a plain term. Encode percentage and pixel
                         * offset in the unit text (thousandths of a unit, so
                         * the ident stays free of '.'):
                         *   0agbcalcP100000X-24000  ==  100% - 24px
                         * parseValue() recognises the prefix and builds a
                         * CSS_CALC_LENGTH primitive from it. */
                        char buf[96];
                        snprintf(buf, sizeof(buf), "0agbcalcP%ldX%ld",
                                 (long)(result.percent < 0 ? result.percent * 1000 - 0.5 : result.percent * 1000 + 0.5),
                                 (long)(result.number < 0 ? result.number * 1000 - 0.5 : result.number * 1000 + 0.5));
                        for (const char* p = buf; *p; ++p) out.push_back((UChar)*p);
                    } else if (result.isLength) {
                        appendNumber(result.number, "px");
                    } else {
                        appendNumber(result.number, 0);
                    }
                    changed = true;
                    i = j;
                    continue;
                }
            }
            /* Not foldable. A calc() with font-relative units only needs the
             * element's font size, which a stylesheet parse does not have: wrap
             * the expression in a quoted placeholder so the declaration still
             * parses (`expr` accepts a string term), and let parseValue() keep
             * it as a raw value for the per-element pass (hist-lessons R88). */
            {
                bool fontRelative = false;

                for (unsigned k = exprStart; k + 1 < j; ++k) {
                    if ((chars[k] >= '0' && chars[k] <= '9')) {
                        unsigned u = k + 1;

                        while (u < j && ((chars[u] >= '0' && chars[u] <= '9') || chars[u] == '.'))
                            ++u;
                        if (u + 2 <= j && ((chars[u] == 'e' && chars[u+1] == 'm')
                                           || (chars[u] == 'e' && chars[u+1] == 'x')
                                           || (chars[u] == 'c' && chars[u+1] == 'h'))) {
                            fontRelative = true;
                            break;
                        }
                        if (u + 3 <= j && chars[u] == 'r' && chars[u+1] == 'e' && chars[u+2] == 'm') {
                            fontRelative = true;
                            break;
                        }
                    }
                }

                if (fontRelative && emPx <= 0) {
                    /* An ident token is the one term the 2008 grammar always
                     * accepts; hex keeps the expression inside identifier
                     * characters. parseValue() turns it back into a raw
                     * `calc(...)` value for the per-element pass. */
                    const char* prefix = "agbfontcalcx";
                    static const char hex[] = "0123456789abcdef";

                    for (const char* p = prefix; *p; ++p) out.push_back((UChar)*p);
                    for (unsigned k = exprStart; k < j; ++k) {
                        UChar ch = chars[k];
                        out.push_back((UChar)hex[(ch >> 4) & 0xF]);
                        out.push_back((UChar)hex[ch & 0xF]);
                    }
                    changed = true;
                    i = j;
                    continue;
                }
            }
            /* Not foldable: copy the whole calc(...) verbatim. */
            for (unsigned k = i; k < j; ++k) out.push_back(chars[k]);
            i = j;
            continue;
        }

        out.push_back(chars[i]);
        ++i;
    }

    if (!changed)
        return css;
    return String(&out[0], (unsigned)out.size());
}

/* Custom properties often build on each other:
 *   --w: calc(100vw - 76px - var(--left-nav-width));
 *   --card: calc((var(--w) - var(--count) * var(--gap)) / var(--n));
 * One substitution pass only resolves the plain constants, so repeat
 * substitute + fold until it stabilises: after the first pass --w is a folded
 * `844px`, and the second pass can then fold --card. */
static String foldCalcIteratively(const String& css)
{
    String text = css;

    for (int pass = 0; pass < 3; ++pass) {
        String next = foldCalcConstants(substituteCalcVariables(text));

        if (next == text)
            break;
        text = next;
    }

    return text;
}

/* ---- #RRGGBBAA / #RGBA -> rgba() -----------------------------------------
 * The 2008 colour tokenizer only knows 3/6-digit hex (tokenizer.flex's
 * `hexcolor` rule); an 8-digit colour splits into "#RRGGBB" + a stray ident and
 * the declaration is dropped. Modern design systems emit these (v.qq.com's
 * JS-driven hero gradient is #8A4726F2 ...), so rewrite the value text into the
 * rgba() form the old parser understands. Only inside declaration values:
 * selectors are left alone, and comments/strings/url() are copied verbatim. */
static bool isHexColorDigit(UChar c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static unsigned hexColorVal(UChar c)
{
    if (c >= '0' && c <= '9') return (unsigned)(c - '0');
    if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a' + 10);
    return (unsigned)(c - 'A' + 10);
}

/* ---- vw/vh/vmin/vmax -> px ----------------------------------------------
 * The 2008 engine has no viewport units. The browser viewport is known when a
 * stylesheet or declaration is parsed, so bake them into px here; this keeps
 * `width: 100vw`, `height: 100vh` and `calc((100vw - 76px) / 3)` working (the
 * constant calc folder then handles the arithmetic). Units inside strings,
 * comments and url() are copied verbatim. */
static bool isUnitChar(UChar c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_';
}

/* ---- ::-webkit-scrollbar -> scrollbar-width ------------------------------
 * The 2008 selector grammar has no pseudo-element for scrollbars, so a rule
 * like `html::-webkit-scrollbar{display:none}` is not just ignored - it can
 * poison the whole declaration block. Modern sites use it to hide scrollbars
 * without giving up scrolling, so translate the two hiding idioms into the
 * property this engine does understand:
 *
 *     X::-webkit-scrollbar{display:none}  ->  X{scrollbar-width:none}
 *     X::-webkit-scrollbar{width:0}       ->  X{scrollbar-width:none}
 *
 * Every other `::-webkit-scrollbar*` rule (thumb/track/button/corner styling)
 * is dropped: this engine paints native scrollbars, so those declarations had
 * no effect anyway. At-rule bodies (@media, @supports) are rewritten
 * recursively. */
static bool selectorPartHidesScrollbar(const String& part)
{
    int pos = part.find("-webkit-scrollbar");
    if (pos < 0)
        return false;

    /* -thumb/-track/... style the scrollbar; they never hide it. */
    unsigned suffix = (unsigned)(pos + 17); /* strlen("-webkit-scrollbar") */
    if (suffix < part.length() && (part[suffix] == '-' || (part[suffix] >= 'a' && part[suffix] <= 'z')))
        return false;

    return true;
}

static String scrollbarSelectorPrefix(const String& part)
{
    int pos = part.find("-webkit-scrollbar");
    if (pos < 0)
        return part;

    unsigned end = (unsigned)pos;
    while (end > 0 && part[end - 1] == ':')
        --end;

    String prefix = part.substring(0, end).stripWhiteSpace();
    return prefix.isEmpty() ? String("*") : prefix;
}

static String scrollbarBlockDeclarations(const String& body)
{
    String lower = body.lower();

    if (lower.contains("display:none") || lower.contains("display: none")
        || lower.contains("width:0") || lower.contains("width: 0")
        || lower.contains("height:0") || lower.contains("height: 0"))
        return "scrollbar-width:none";

    return String();
}

static String rewriteScrollbarBlock(const String& css)
{
    String out;
    unsigned len = css.length();
    unsigned i = 0;

    while (i < len) {
        int brace = css.find("{", i);
        if (brace < 0) {
            out += css.substring(i);
            break;
        }

        String prelude = css.substring(i, (unsigned)brace - i).stripWhiteSpace();

        /* Find the matching close brace (declaration blocks do not nest, but
         * at-rules do). */
        int depth = 0;
        int close = -1;
        for (unsigned k = (unsigned)brace; k < len; ++k) {
            UChar c = css[k];

            if (c == '"' || c == '\'') {
                UChar quote = c;
                for (++k; k < len && css[k] != quote; ++k) {
                    if (css[k] == '\\')
                        ++k;
                }
                continue;
            }
            if (c == '{')
                ++depth;
            else if (c == '}') {
                if (--depth == 0) {
                    close = (int)k;
                    break;
                }
            }
        }

        if (close < 0) {
            out += css.substring(i);
            break;
        }

        String body = css.substring((unsigned)brace + 1, (unsigned)close - brace - 1);

        if (prelude.startsWith("@")) {
            out += prelude + "{" + rewriteScrollbarBlock(body) + "}";
        } else if (prelude.contains("-webkit-scrollbar")) {
            String declarations = scrollbarBlockDeclarations(body);

            if (!declarations.isEmpty()) {
                String selectors;

                for (unsigned start = 0, k = 0; k <= prelude.length(); ++k) {
                    if (k < prelude.length() && prelude[k] != ',')
                        continue;

                    String one = prelude.substring(start, k - start).stripWhiteSpace();
                    start = k + 1;

                    if (!selectorPartHidesScrollbar(one))
                        continue;

                    if (!selectors.isEmpty())
                        selectors += ",";
                    selectors += scrollbarSelectorPrefix(one);
                }

                if (!selectors.isEmpty())
                    out += selectors + "{" + declarations + "}";
            }
            /* Every other scrollbar pseudo rule is dropped entirely. */
        } else {
            out += prelude + "{" + body + "}";
        }

        i = (unsigned)close + 1;
    }

    return out;
}

static String rewriteWebkitScrollbarRules(const String& css)
{
    if (!css.contains("-webkit-scrollbar"))
        return css;

    return rewriteScrollbarBlock(css);
}

/* The name written into the stylesheet for 100vw. rewriteCustomPropertyNames()
 * turns a token-initial `--x` into `-agb-x` (so a page's `--x` cannot clash
 * with the user agent's), which means the declaration ends up carrying
 * `-agb-` + this. The registration next to the rewrite uses that form. */
static String viewportUnitVariableName(int kind, const String& numberText)
{
    static const char* const unitNames[] = { "vw", "vh", "vmin", "vmax" };
    String name = String::format("--vwunit-%s-", unitNames[kind]);

    for (unsigned i = 0; i < numberText.length(); ++i) {
        UChar c = numberText[i];
        bool identChar = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');

        name += identChar ? String(&c, 1) : String("_");
    }

    return name;
}

/* Does this text mention a viewport unit? A false positive is harmless: the
 * variable would just hold the expression unchanged. */
static bool textHasViewportUnit(const String& text)
{
    for (unsigned i = 0; i + 1 < text.length(); ++i) {
        if (toASCIILower(text[i]) != 'v')
            continue;

        UChar n = toASCIILower(text[i + 1]);

        if (n == 'w' || n == 'h')
            return true;

        if (n == 'm' && i + 3 < text.length()
            && (toASCIILower(text[i + 2]) == 'i' || toASCIILower(text[i + 2]) == 'a')
            && toASCIILower(text[i + 3]) == 'n')
            return true;
    }

    return false;
}

/* Viewport units at css[i] (the first letter after the number): vw/vh/vmin/
 * vmax plus the dynamic/small/large variants (dvh, svh, lvh, dvw, ...). On
 * desktop the dynamic/small/large viewport equals the visible viewport, so
 * they share the same kind (0=vw 1=vh 2=vmin 3=vmax). Returns the unit length
 * in characters, or 0. */
static unsigned viewportUnitAt(const String& css, unsigned i, int& kind)
{
    unsigned len = css.length();
    if (i >= len) return 0;

    unsigned p = i;
    UChar u0 = (UChar)toASCIILower(css[p]);
    if ((u0 == 'd' || u0 == 's' || u0 == 'l') && p + 1 < len
        && toASCIILower(css[p + 1]) == 'v')
        ++p;
    if (p >= len) return 0;

    UChar v0 = (UChar)toASCIILower(css[p]);
    UChar v1 = (p + 1 < len) ? (UChar)toASCIILower(css[p + 1]) : 0;
    if (v0 != 'v') return 0;

    if (v1 == 'w') { kind = 0; return (p - i) + 2; }
    if (v1 == 'h') { kind = 1; return (p - i) + 2; }
    if (v1 == 'm' && p + 3 < len) {
        UChar m0 = (UChar)toASCIILower(css[p + 2]);
        UChar m1 = (UChar)toASCIILower(css[p + 3]);
        if ((m0 == 'i' || m0 == 'a') && m1 == 'n') {
            kind = (m0 == 'i') ? 2 : 3;
            return (p - i) + 4;
        }
    }
    return 0;
}

/* Does the math-function call contain a var() reference? */
static bool spanContainsVar(const String& span)
{
    for (unsigned i = 0; i + 4 <= span.length(); ++i) {
        if (toASCIILower(span[i]) == 'v' && toASCIILower(span[i + 1]) == 'a'
            && toASCIILower(span[i + 2]) == 'r' && span[i + 3] == '(')
            return true;
    }
    return false;
}

static String rewriteViewportUnits(const String& css, Document* doc)
{
    if (!doc)
        return css;
    if (!doc || !doc->view())
        return css;

    unsigned len = css.length();
    std::vector<UChar> out;
    out.reserve(len + 16);
    unsigned i = 0;

    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            while (i < len) {
                out.push_back(css[i]);
                if (css[i] == '*' && i + 1 < len && css[i + 1] == '/') {
                    out.push_back(css[i + 1]);
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }

        if (c == '"' || c == '\'') {
            UChar quote = c;
            out.push_back(c);
            ++i;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == (UChar)92 && i < len) {
                    out.push_back(css[i]);
                    ++i;
                } else if (d == quote) {
                    break;
                }
            }
            continue;
        }

        if ((c == 'u' || c == 'U') && i + 3 < len
            && (css[i + 1] == 'r' || css[i + 1] == 'R')
            && (css[i + 2] == 'l' || css[i + 2] == 'L') && css[i + 3] == '(') {
            int parens = 0;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '(') ++parens;
                else if (d == ')' && --parens == 0) break;
            }
            continue;
        }

        /* calc()/min()/max()/clamp() containing viewport units or var().
         * The 2008 grammar has no '+' production and cannot parse calc() as
         * text, so a calc() with a var() cannot be folded statically at parse
         * time: it must see the element's custom properties. Hand the whole
         * expression to the document as a template variable; the declaration
         * only carries var(--vwunit-calc-N), which expandVariables() resolves
         * per element (so a runtime --x override re-evaluates the calc()). */
        {
            unsigned fnLen = mathFunctionNameAt(css.characters(), len, i);
            if (fnLen) {
                unsigned end = i + fnLen + 1;
                int parens = 1;

                while (end < len && parens) {
                    UChar d = css[end];

                    if (d == '"' || d == '\'') {
                        UChar quote = d;

                        ++end;
                        while (end < len) {
                            if (css[end] == (UChar)92 && end + 1 < len)
                                end += 2;
                            else if (css[end++] == quote)
                                break;
                        }
                        continue;
                    }
                    if (d == '(') ++parens;
                    else if (d == ')') --parens;
                    ++end;
                }

                if (!parens) {
                    String span = css.substring(i, end - i);

                    if (textHasViewportUnit(span) || spanContainsVar(span)) {
                        String name = doc->addViewportCalc(span);
                        String text = "var(";
                        text += name;
                        text += ")";

                        for (unsigned k = 0; k < text.length(); ++k)
                            out.push_back(text[k]);
                        i = end;
                        continue;
                    }

                    /* Constant expression: leave it for foldCalcConstants(). */
                    while (i < end)
                        out.push_back(css[i++]);
                    continue;
                }
            }
        }

        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < len && css[i + 1] >= '0' && css[i + 1] <= '9')) {
            unsigned start = i;
            while (i < len && ((css[i] >= '0' && css[i] <= '9') || css[i] == '.'))
                ++i;
            unsigned numEnd = i;
            String numText = css.substring(start, numEnd - start);
            double number = numText.deprecatedString().toDouble();

            if (i < len) {
                int unitLen = 0;
                int unitKind = -1;
                unitLen = (int)viewportUnitAt(css, i, unitKind);

                bool afterOk = (unitLen == 0) || (i + unitLen >= len) || !isUnitChar(css[i + unitLen]);
                if (unitKind >= 0 && afterOk) {
                    /* Keep the unit symbolic instead of baking px: 100vw becomes
                     * var(--agb-vw-100), and Document supplies that variable
                     * from the *current* viewport size. A window resize then
                     * only has to restyle; the stylesheet no longer freezes the
                     * value it saw while parsing (R53 did, and a resized window
                     * kept the old size). */
                    String name = viewportUnitVariableName(unitKind, numText);

                    /* Register the name the declaration will carry:
                     * rewriteCustomPropertyNames() rewrites a token-initial
                     * `--x` into `-agb-x` (one dash), and the expansion at
                     * style-resolution time looks that exact string up. */
                    String storedName = "-agb-";
                    storedName += name.substring(2);
                    doc->noteViewportUnit(unitKind, number, storedName);

                    String text = "var(";
                    text += name;
                    text += ")";
                    for (unsigned k = 0; k < text.length(); ++k)
                        out.push_back(text[k]);
                    i += unitLen;
                    continue;
                }
            }

            for (unsigned k = start; k < numEnd; ++k)
                out.push_back(css[k]);
            continue;
        }

        out.push_back(c);
        ++i;
    }

    return String(&out[0], (unsigned)out.size());
}

static String rewriteHexAlphaColors(const String& css, bool valueOnly)
{
    unsigned len = css.length();
    std::vector<UChar> out;
    out.reserve(len + 32);

    unsigned depth = 0;
    bool inDecl = valueOnly;
    unsigned i = 0;

    while (i < len) {
        UChar c = css[i];

        /* comments */
        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            while (i < len) {
                out.push_back(css[i]);
                if (css[i] == '*' && i + 1 < len && css[i + 1] == '/') {
                    out.push_back(css[i + 1]);
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }

        /* strings */
        if (c == '"' || c == '\'') {
            UChar quote = c;
            out.push_back(c);
            ++i;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '\\' && i < len) {
                    out.push_back(css[i]);
                    ++i;
                } else if (d == quote) {
                    break;
                }
            }
            continue;
        }

        /* url(...) may contain #id references: copy verbatim */
        if ((c == 'u' || c == 'U') && i + 3 < len
            && (css[i + 1] == 'r' || css[i + 1] == 'R')
            && (css[i + 2] == 'l' || css[i + 2] == 'L') && css[i + 3] == '(') {
            int parens = 0;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '(') ++parens;
                else if (d == ')' && --parens == 0) break;
            }
            continue;
        }

        if (c == '{') { ++depth; inDecl = false; out.push_back(c); ++i; continue; }
        if (c == '}') { if (depth) --depth; inDecl = false; out.push_back(c); ++i; continue; }
        if (c == ';') { inDecl = false; out.push_back(c); ++i; continue; }
        if (c == ':' && depth > 0) { inDecl = true; out.push_back(c); ++i; continue; }

        if (c == '#' && inDecl) {
            unsigned j = i + 1;
            while (j < len && isHexColorDigit(css[j]))
                ++j;
            unsigned n = j - i - 1;
            UChar after = j < len ? css[j] : 0;
            bool delim = (after == 0 || after == ';' || after == ',' || after == ')'
                          || after == ' ' || after == '\t' || after == '\n' || after == '\r'
                          || after == '!' || after == '}');
            if ((n == 8 || n == 4) && delim) {
                unsigned r, g, b, a;
                if (n == 8) {
                    r = hexColorVal(css[i + 1]) * 16 + hexColorVal(css[i + 2]);
                    g = hexColorVal(css[i + 3]) * 16 + hexColorVal(css[i + 4]);
                    b = hexColorVal(css[i + 5]) * 16 + hexColorVal(css[i + 6]);
                    a = hexColorVal(css[i + 7]) * 16 + hexColorVal(css[i + 8]);
                } else {
                    r = hexColorVal(css[i + 1]) * 0x11;
                    g = hexColorVal(css[i + 2]) * 0x11;
                    b = hexColorVal(css[i + 3]) * 0x11;
                    a = hexColorVal(css[i + 4]) * 0x11;
                }
                String text = String::format("rgba(%u, %u, %u, %.3f)", r, g, b, a / 255.0);
                for (unsigned k = 0; k < text.length(); ++k)
                    out.push_back(text[k]);
                i = j;
                continue;
            }
        }

        out.push_back(c);
        ++i;
    }

    return String(&out[0], (unsigned)out.size());
}

/* env(safe-area-inset-*): desktop has no safe-area insets, so drop the
 * environment lookup to 0px (or its supplied fallback). Without this the
 * 2008 grammar rejects the whole declaration (`padding: 6px 12px
 * calc(6px + env(safe-area-inset-bottom))`), costing the footer 12px and
 * shifting every flex sibling above it. */
static String rewriteEnvFunctions(const String& css)
{
    const UChar* p = css.characters();
    int n = css.length();
    std::vector<UChar> out;
    out.reserve((size_t)n + 8);
    int i = 0;

    while (i < n) {
        UChar c = p[i];

        if (c == '/' && i + 1 < n && p[i + 1] == '*') {
            out.push_back(c);
            out.push_back(p[++i]);
            ++i;
            while (i < n) {
                out.push_back(p[i]);
                if (p[i] == '*' && i + 1 < n && p[i + 1] == '/') {
                    out.push_back(p[++i]);
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            UChar q = c;
            out.push_back(c);
            ++i;
            while (i < n) {
                UChar d = p[i++];
                out.push_back(d);
                if (d == '\\' && i < n)
                    out.push_back(p[i++]);
                else if (d == q)
                    break;
            }
            continue;
        }

        int envStart = -1;
        if ((c == 'e' || c == 'E') && i + 3 < n
            && (p[i + 1] == 'n' || p[i + 1] == 'N')
            && (p[i + 2] == 'v' || p[i + 2] == 'V')
            && p[i + 3] == '(') {
            bool boundary = (i == 0);
            if (!boundary) {
                UChar prev = p[i - 1];
                boundary = !((prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z')
                             || (prev >= '0' && prev <= '9') || prev == '_' || prev == '-');
            }
            if (boundary)
                envStart = i;
        }
        if (envStart < 0) {
            out.push_back(c);
            ++i;
            continue;
        }

        int open = envStart + 2;
        int depth = 0;
        int close = -1;
        int q = 0;
        for (int k = open; k < n; ++k) {
            UChar d = p[k];
            if (q) {
                if (d == '\\') ++k;
                else if (d == (UChar)q) q = 0;
                continue;
            }
            if (d == '"' || d == '\'') { q = d; continue; }
            if (d == '(') ++depth;
            else if (d == ')') {
                --depth;
                if (depth == 0) { close = k; break; }
            }
        }
        if (close < 0) {
            out.push_back(c);
            ++i;
            continue;
        }

        int argStart = open + 1;
        int argEnd = close;
        int comma = -1;
        int pdepth = 0;
        q = 0;
        for (int k = argStart; k < argEnd; ++k) {
            UChar d = p[k];
            if (q) {
                if (d == '\\') ++k;
                else if (d == (UChar)q) q = 0;
                continue;
            }
            if (d == '"' || d == '\'') { q = d; continue; }
            if (d == '(') ++pdepth;
            else if (d == ')') { if (pdepth > 0) --pdepth; }
            else if (d == ',' && pdepth == 0) { comma = k; break; }
        }
        String replacement;
        if (comma >= 0 && comma + 1 < argEnd) {
            replacement = css.substring(comma + 1, argEnd - comma - 1);
            replacement = trimCopy(replacement);
        }
        if (replacement.isEmpty() || replacement == "none" || replacement == "initial")
            replacement = "0px";
        replacement = rewriteEnvFunctions(replacement);
        for (int k = 0; k < replacement.length(); ++k)
            out.push_back(replacement[k]);
        i = close + 1;
    }

    if (out.empty())
        return String();
    return String(&out[0], (unsigned)out.size());
}
void CSSParser::parseSheet(CSSStyleSheet* sheet, const String& string)
{
    styleElement = sheet;
    defaultNamespace = starAtom; // Reset the default namespace.

    /* Custom properties are expanded while this sheet is parsed, so the table
     * only has to outlive one sheet: clearing it here keeps a page (or the
     * next one) from inheriting a previous sheet's values. */
    clearCustomProperties();

    /* AGB_CSS_PROFILE=1: the rewrite chain runs several full passes over the
     * sheet before the yacc grammar starts; when a big inline sheet stalls the
     * parse, this says which pass is slow. Same passes as the previous
     * one-liner, now sequential. */
    const char* profile = getenv("AGB_CSS_PROFILE");
    double passStart = profile ? currentTime() : 0.0;
#define AGA_CSS_TIME(name, s) \
    if (profile) { fprintf(stderr, "[css] %-26s %8.1fms len=%u\n", name, \
        (currentTime() - passStart) * 1000.0, (unsigned)(s).length()); \
        passStart = currentTime(); }

    String s1 = hoistPageRules(string);
    AGA_CSS_TIME("hoistPageRules", s1);
    String s1a = rewriteEnvFunctions(s1);
    AGA_CSS_TIME("rewriteEnvFunctions", s1a);
    String s1b = rewriteColorMix(s1a, false, document());
    AGA_CSS_TIME("rewriteColorMix", s1b);
    String s2 = rewriteHexAlphaColors(s1b, false);
    AGA_CSS_TIME("rewriteHexAlphaColors", s2);
    String s3 = rewriteViewportUnits(s2, document());
    AGA_CSS_TIME("rewriteViewportUnits", s3);
    String s4 = foldCalcIteratively(s3);
    AGA_CSS_TIME("foldCalcIteratively", s4);
    String s5 = rewriteCustomPropertyNames(s4);
    AGA_CSS_TIME("rewriteCustomPropertyNames", s5);
    String s6 = rewriteBareMediaQueries(s5);
    AGA_CSS_TIME("rewriteBareMediaQueries", s6);
    String sScope = rewriteShadowScopedSelectors(s6, sheet ? sheet->shadowScope() : 0);
    AGA_CSS_TIME("rewriteShadowScopedSelectors", sScope);
    if (getenv("AGB_SHADOW_DEBUG") && sheet && sheet->shadowScope() > 0)
        fprintf(stderr, "[shadow] scoped css (scope %d): %s\n", sheet->shadowScope(),
                sScope.utf8().data());
    String s7 = rewriteMediaQueryRem(sScope, initialMediaFontPx());
    AGA_CSS_TIME("rewriteMediaQueryRem", s7);
    String s8 = rewriteIsWhereSelectors(s7);
    AGA_CSS_TIME("rewriteIsWhereSelectors", s8);
    String s8b = rewriteNthSelectors(s8, document());
    AGA_CSS_TIME("rewriteNthSelectors", s8b);
    String s9 = foldCalcConstants(s8b);
    AGA_CSS_TIME("foldCalcConstants", s9);

    setupParser("", rewriteWebkitScrollbarRules(s9), "");

    CSSParser* old = currentParser;
    currentParser = this;
    double parseStart = profile ? currentTime() : 0.0;
    cssyyparse(this);
    if (profile)
        fprintf(stderr, "[css] %-26s %8.1fms rules=%u\n", "cssyyparse",
                (currentTime() - parseStart) * 1000.0,
                (unsigned)styleElement->length());
    currentParser = old;

    /* The agb-page-<n> placeholder rules are @page rules: put the real rule
     * type back, in the position the author wrote it. */
    if (!m_pageRuleSelectors.isEmpty())
        restorePageRules();

    rule = 0;
}

static bool isPageRuleIdentChar(UChar c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c > 127;
}

/* Index just past the '}' matching the '{' at `open`, skipping comments and
 * strings; css.length() when the block is unterminated. */
static unsigned skipCssBlock(const String& css, unsigned open)
{
    unsigned len = css.length();
    unsigned depth = 0;
    unsigned i = open;

    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/'))
                ++i;
            i += 2;
            continue;
        }

        if (c == '"' || c == '\'') {
            ++i;
            while (i < len && css[i] != c) {
                if (css[i] == '\\' && i + 1 < len)
                    ++i;
                ++i;
            }
            ++i;
            continue;
        }

        if (c == '{')
            ++depth;
        else if (c == '}') {
            --depth;
            if (!depth)
                return i + 1;
        }
        ++i;
    }

    return len;
}

/* @page is not in the 2008 grammar: `page` only has its error alternatives
 * (the real production is commented out in CSSGrammar.y, and regenerating with
 * a different bison major version would rewrite the whole checked-in parser).
 * So lift the rule out of the text here, the same way calc(), custom
 * properties, viewport units and `:is()` are handled: the block body becomes
 * the declaration list of a placeholder style rule whose selector is
 * `agb-page-<n>` (a valid type selector that matches no element), and
 * restorePageRules() swaps each placeholder for a CSSPageRule once the
 * grammar has parsed the declarations. Source order is preserved, which a
 * simpler "parse @page separately and append" would lose.
 *
 * `@page` nested in another at-rule stays a placeholder (the nested rule is
 * not in m_parsedStyleObjects): it parses harmlessly and the page rule is
 * lost, as it was before. @page margin boxes (@top-left { ... }) are CSS3
 * Paged Media and are not handled at all. */
String CSSParser::hoistPageRules(const String& css)
{
    unsigned len = css.length();
    unsigned i = 0;

    /* Built into a growing vector, not a String: String::append copies the
     * whole buffer on every append (StringImpl has no capacity), so a
     * per-character accumulation here made big sheets quadratic - a 159 KB
     * sheet spent ~1.1 s in this pass alone while the other passes and the
     * gay grammar together take ~100 ms. Same pattern as the other rewrite
     * passes below. */
    std::vector<UChar> out;
    out.reserve(len + 64);

    m_pageRuleSelectors.clear();

    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            unsigned end = i + 2;

            while (end + 1 < len && !(css[end] == '*' && css[end + 1] == '/'))
                ++end;
            end = (end + 1 < len) ? end + 2 : len;
            out.insert(out.end(), css.characters() + i, css.characters() + end);
            i = end;
            continue;
        }

        if (c == '"' || c == '\'') {
            unsigned end = i + 1;

            while (end < len && css[end] != c) {
                if (css[end] == '\\' && end + 1 < len)
                    ++end;
                ++end;
            }
            if (end < len)
                ++end;
            out.insert(out.end(), css.characters() + i, css.characters() + end);
            i = end;
            continue;
        }

        if (c == '@' && i + 5 <= len && css.substring(i, 5).lower() == "@page" &&
            (i + 5 == len || !isPageRuleIdentChar(css[i + 5]))) {
            unsigned brace = i + 5;

            /* selector text up to '{', skipping comments */
            while (brace < len && css[brace] != '{') {
                if (css[brace] == '/' && brace + 1 < len && css[brace + 1] == '*') {
                    brace += 2;
                    while (brace + 1 < len && !(css[brace] == '*' && css[brace + 1] == '/'))
                        ++brace;
                    brace += 2;
                    continue;
                }
                ++brace;
            }

            if (brace < len) {
                unsigned end = skipCssBlock(css, brace);

                if (end > brace + 1 && css[end - 1] == '}') {
                    String selectorText = css.substring(i + 5, brace - (i + 5)).stripWhiteSpace();
                    String body = css.substring(brace + 1, end - 1 - (brace + 1));

                    /* The ordinal is the number of page rules seen BEFORE this
                     * one (restorePageRules() indexes m_pageRuleSelectors by
                     * it); append before building the placeholder and the
                     * first rule would come out "agb-page-1" and be skipped. */
                    CString ordinal(String::number((int)m_pageRuleSelectors.size()).utf8().data());
                    m_pageRuleSelectors.append(selectorText);

                    out.push_back('a'); out.push_back('g'); out.push_back('b');
                    out.push_back('-'); out.push_back('p'); out.push_back('a');
                    out.push_back('g'); out.push_back('e'); out.push_back('-');
                    /* the ordinal digits of the placeholder selector */
                    for (const char* p = ordinal.data(); *p; ++p)
                        out.push_back((UChar)*p);
                    out.push_back(' ');
                    out.push_back('{');
                    out.insert(out.end(), body.characters(), body.characters() + body.length());
                    out.push_back('}');
                    out.push_back(' ');
                    i = end;
                    continue;
                }
            }
        }

        out.push_back(c);
        ++i;
    }

    if (out.empty())
        return css;

    return String(&out[0], (unsigned)out.size());
}

void CSSParser::restorePageRules()
{
    if (!styleElement || !styleElement->isCSSStyleSheet())
        return;

    /* The grammar appends each parsed rule to the sheet itself
     * (`p->styleElement->append($2)` in the rule_list action), so the
     * placeholder has to be swapped there, not in m_parsedStyleObjects. */
    StyleList* sheet = static_cast<StyleList*>(styleElement);
    unsigned count = sheet->length();
    unsigned i;

    for (i = 0; i < count; ++i) {
        StyleBase* base = sheet->item(i);

        if (!base || !base->isStyleRule())
            continue;

        CSSStyleRule* styleRule = static_cast<CSSStyleRule*>(base);
        String selector = styleRule->selectorText();

        if (!selector.startsWith("agb-page-"))
            continue;

        int index = selector.substring(9).toInt();

        if (index < 0 || (unsigned)index >= m_pageRuleSelectors.size())
            continue;

        /* Keep the parsed declaration, drop the placeholder selector. The
         * RefPtr adds a reference before the declaration changes owner, so the
         * placeholder rule can go away without taking it along. */
        RefPtr<CSSMutableStyleDeclaration> declaration = styleRule->declaration();
        CSSPageRule* pageRule = new CSSPageRule(sheet);

        pageRule->setSelectorTextFromParser(m_pageRuleSelectors[index]);
        pageRule->setDeclaration(declaration.release());

        sheet->insert(i, pageRule);
        sheet->remove(i + 1);
    }

    m_pageRuleSelectors.clear();
}

PassRefPtr<CSSRule> CSSParser::parseRule(CSSStyleSheet *sheet, const String &string)
{
    styleElement = sheet;
    
    setupParser("@-webkit-rule{", string, "} ");

    CSSParser* old = currentParser;
    currentParser = this;
    cssyyparse(this);
    currentParser = old;

    return rule.release();
}

/* Custom properties are no longer collected in a process-wide table (they are
 * kept as declarations and resolved per element, see CSSStyleSelector), so
 * there is nothing to clear when a sheet finishes. Kept because the callers and
 * the header still reference it. */
void CSSParser::clearCustomProperties(void)
{
}

static bool isCombinatorChar(UChar c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '>' || c == '+' || c == '~';
}

/* Splits a selector list on top-level commas (parentheses and strings are
 * respected). */
static void splitSelectorList(const String& list, Vector<String>& out)
{
    unsigned start = 0;
    int depth = 0;

    for (unsigned i = 0; i <= list.length(); ++i) {
        UChar c = (i < list.length()) ? list[i] : (UChar)',';

        if (c == '"' || c == '\'') {
            UChar quote = c;

            for (++i; i < list.length() && list[i] != quote; ++i) {
                if (list[i] == '\\')
                    ++i;
            }
            continue;
        }
        if (c == '(')
            ++depth;
        else if (c == ')') {
            if (depth > 0)
                --depth;
        } else if (depth == 0 && (c == ',' || i == list.length())) {
            String one = list.substring(start, i - start).stripWhiteSpace();

            if (!one.isEmpty())
                out.append(one);
            start = i + 1;
        }
    }
}

/* ':-webkit-any()' is Chrome's legacy spelling of ':is()' (the CSS-in-JS
 * compiler behind the DeepSeek login page still emits it). Normalise it first
 * so the rest of the rewrite only has to know about ':is()'. */
static String normalizeAnyPseudo(const String& selector)
{
    const String anyPseudo(":-webkit-any(");
    String result;
    unsigned length = selector.length();

    for (unsigned i = 0; i < length; ++i) {
        if (i + anyPseudo.length() <= length && selector.substring(i, anyPseudo.length()) == anyPseudo) {
            result += ":is(";
            i += anyPseudo.length() - 1;
            continue;
        }
        result.append(selector[i]);
    }

    return result;
}

/* ':not(:is(a, b))' -> ':not(a):not(b)'.
 *
 * Selectors 4 allows a selector list inside :not(); the 2008 grammar only takes
 * one simple selector, and the current ':is()' expansion skips anything nested
 * in another pseudo-class. A generated stylesheet writes logical properties as
 *   .x:not(:is(:lang(ae), :lang(ar), ...)) { margin-right: 12px }
 * (the :lang() list is the RTL exclusion). Without distribution the parser
 * rejects the selector and silently drops the declaration - DeepSeek's
 * verify-code divider lost its 12px gap that way.
 *
 * Only the form where :not() holds exactly the functional pseudo-class is
 * rewritten; anything else is left untouched. */
static bool expandNotIsOnce(const String& selector, String& result)
{
    const String notPseudo(":not(");
    unsigned length = selector.length();

    for (unsigned i = 0; i + notPseudo.length() <= length; ++i) {
        if (selector.substring(i, notPseudo.length()) != notPseudo)
            continue;

        unsigned argStart = i + notPseudo.length();

        while (argStart < length && (selector[argStart] == ' ' || selector[argStart] == '\t' || selector[argStart] == '\n'))
            ++argStart;

        bool isIs = selector.substring(argStart, 4) == String(":is(");
        bool isWhere = selector.substring(argStart, 7) == String(":where(");

        if (!isIs && !isWhere)
            continue;

        unsigned innerStart = argStart + (isIs ? 4 : 7);
        int depth = 1;
        unsigned close = innerStart;

        for (; close < length && depth > 0; ++close) {
            if (selector[close] == '(')
                ++depth;
            else if (selector[close] == ')')
                --depth;
        }
        if (depth != 0)
            return false;

        unsigned notClose = close;

        while (notClose < length && (selector[notClose] == ' ' || selector[notClose] == '\t' || selector[notClose] == '\n'))
            ++notClose;
        if (notClose >= length || selector[notClose] != ')')
            continue;               /* :not() holds more than the pseudo-class */

        String inner = selector.substring(innerStart, close - 1 - innerStart);
        Vector<String> parts;
        splitSelectorList(inner, parts);

        if (parts.isEmpty())
            return false;

        for (unsigned k = 0; k < parts.size(); ++k)
            for (unsigned j = 0; j < parts[k].length(); ++j)
                if (isCombinatorChar(parts[k][j]))
                    return false;   /* complex argument: not supported */

        String distributed;

        for (unsigned k = 0; k < parts.size(); ++k) {
            distributed += ":not(";
            distributed += parts[k].stripWhiteSpace();
            distributed += ")";
        }

        result = selector.substring(0, i) + distributed + selector.substring(notClose + 1);
        return true;
    }

    return false;
}

/* Runs expandNotIsOnce over a whole selector list until none is left. */
static String expandNotIsList(const String& list)
{
    String current = list;

    for (int guard = 0; guard < 8; ++guard) {
        Vector<String> selectors;
        splitSelectorList(current, selectors);

        bool changed = false;
        String rebuilt;

        for (unsigned i = 0; i < selectors.size(); ++i) {
            String expanded;

            if (expandNotIsOnce(selectors[i], expanded)) {
                if (i)
                    rebuilt += ", ";
                rebuilt += expanded;
                changed = true;
            } else {
                if (i)
                    rebuilt += ", ";
                rebuilt += selectors[i];
            }
        }

        if (!changed)
            break;
        current = rebuilt;
    }

    return current;
}

/* Expands every ':is()'/':where()' of one selector (which may become several).
 * Returns true when something was expanded. */
static bool expandOneSelector(const String& selector, String& result)
{
    unsigned length = selector.length();
    int depth = 0;

    for (unsigned i = 0; i < length; ++i) {
        UChar c = selector[i];

        if (c == '"' || c == '\'') {
            UChar quote = c;

            for (++i; i < length && selector[i] != quote; ++i) {
                if (selector[i] == '\\')
                    ++i;
            }
            continue;
        }
        if (c == '(') {
            ++depth;
            continue;
        }
        if (c == ')') {
            if (depth > 0)
                --depth;
            continue;
        }
        if (depth != 0 || c != ':' || i + 3 >= length || (selector[i + 1] != 'i' && selector[i + 1] != 'w'))
            continue;

        bool isIs = (selector.substring(i, 4) == String(":is("));
        bool isWhere = (selector.substring(i, 7) == String(":where("));

        if (!isIs && !isWhere)
            continue;

        unsigned innerStart = isIs ? i + 4 : i + 7;
        int innerDepth = 1;
        unsigned closeParen = innerStart;

        for (; closeParen < length && innerDepth > 0; ++closeParen) {
            if (selector[closeParen] == '(')
                ++innerDepth;
            else if (selector[closeParen] == ')')
                --innerDepth;
        }
        if (innerDepth != 0)
            return false;           /* unbalanced: leave it alone */

        String inner = selector.substring(innerStart, closeParen - 1 - innerStart);

        /* Where the compound this pseudo-class belongs to starts: after the last
         * top-level combinator of the prefix. */
        unsigned compoundStart = 0;
        int prefixDepth = 0;

        for (unsigned k = 0; k < i; ++k) {
            UChar pc = selector[k];

            if (pc == '(')
                ++prefixDepth;
            else if (pc == ')')
                --prefixDepth;
            else if (prefixDepth == 0 && isCombinatorChar(pc))
                compoundStart = k + 1;
        }

        String prefix = selector.substring(0, compoundStart);
        String compound = selector.substring(compoundStart, i - compoundStart);
        String suffix = selector.substring(closeParen);

        Vector<String> parts;
        splitSelectorList(inner, parts);

        if (parts.isEmpty())
            return false;

        for (unsigned k = 0; k < parts.size(); ++k) {
            for (unsigned j = 0; j < parts[k].length(); ++j) {
                if (isCombinatorChar(parts[k][j]))
                    return false;   /* complex argument: not supported */
            }
        }

        String expanded;

        for (unsigned k = 0; k < parts.size(); ++k) {
            if (k)
                expanded += ", ";

            /* A type selector has to go first in a compound ('#a' + 'p' is
             * 'p#a', not '#ap'). */
            UChar first = parts[k].isEmpty() ? (UChar)0 : parts[k][0];
            bool typeLike = (first >= 'a' && first <= 'z') || (first >= 'A' && first <= 'Z') ||
                            first == '*' || first == '_' || first == '-';

            if (typeLike)
                expanded += prefix + parts[k] + compound + suffix;
            else
                expanded += prefix + compound + parts[k] + suffix;
        }

        result = expanded;
        return true;
    }

    return false;
}

/* Expands a whole selector list (a rule prelude) until no ':is()'/':where()'
 * is left. */
static String expandSelectorList(const String& prelude)
{
    String list = prelude;

    for (int guard = 0; guard < 16; ++guard) {
        Vector<String> selectors;
        splitSelectorList(list, selectors);

        bool changed = false;
        String rebuilt;

        for (unsigned i = 0; i < selectors.size(); ++i) {
            String expanded;

            if (expandOneSelector(selectors[i], expanded)) {
                if (i)
                    rebuilt += ", ";
                rebuilt += expanded;
                changed = true;
            } else {
                if (i)
                    rebuilt += ", ";
                rebuilt += selectors[i];
            }
        }

        if (!changed)
            break;
        list = rebuilt;
    }

    return list;
}

/* Removes comments from a selector prelude before the text-based rewrites run.
 * Those rewrites parse quotes, and an apostrophe inside a comment
 * ("DeepSeek's verify-code divider", between comment delimiters) looks like a
 * string start: the
 * splitter swallowed the selector that followed and the rule silently vanished.
 * Comments carry no meaning in a prelude. */
static String stripCommentsFromSelector(const String& selector)
{
    String result;
    unsigned length = selector.length();

    for (unsigned i = 0; i < length; ++i) {
        if (selector[i] == '/' && i + 1 < length && selector[i + 1] == '*') {
            i += 2;
            while (i + 1 < length && !(selector[i] == '*' && selector[i + 1] == '/'))
                ++i;
            ++i;                    /* the loop's ++i moves past the '/' */
            result.append(' ');
            continue;
        }
        if (selector[i] == '"' || selector[i] == '\'') {
            UChar quote = selector[i];

            result.append(selector[i]);
            for (++i; i < length && selector[i] != quote; ++i) {
                if (selector[i] == '\\' && i + 1 < length)
                    result.append(selector[i++]);
                result.append(selector[i]);
            }
            if (i < length)
                result.append(selector[i]);
            continue;
        }
        result.append(selector[i]);
    }

    return result;
}

/* ':is(sel, sel)' and ':where(sel, sel)' (Selectors 4).
 *
 * The 2008 selector grammar has no production for a selector list inside a
 * pseudo-class, and nesting one in the yacc grammar is a large change for a
 * feature that is almost always written in its simple form. Expand the
 * pseudo-class textually instead: 'p:is(.a, .b) span' becomes
 * 'p.a span, p.b span', which the existing grammar parses as ordinary
 * selectors.
 *
 * Only the simple, top-level form is expanded: the arguments must be simple
 * selectors (no combinators) and the pseudo-class must not sit inside another
 * pseudo-class' parentheses. Anything else is left untouched, so it simply does
 * not match - the same failure mode as before. */
static String rewriteIsWhereSelectors(const String& css)
{
    if (!css.contains(":is(") && !css.contains(":where(") && !css.contains(":-webkit-any("))
        return css;

    /* Walk the sheet and rewrite only rule preludes (the text between a block
     * opening brace and the next '{'). Declaration blocks are copied verbatim,
     * so a prelude is never copied twice and strings/comments stay untouched.
     *
     * A stack is needed because group rules ('@media { ... }') contain rules,
     * not declarations: inside them the text between '}' and '{' is a prelude
     * again. */
    std::vector<UChar> out;
    const UChar* text = css.characters();
    unsigned length = css.length();
    unsigned segmentStart = 0;
    unsigned i = 0;
    Vector<bool> blockStack;            /* true = the block holds declarations */
    bool inDeclarations = false;

    out.reserve(length + 64);

    while (i < length) {
        UChar c = text[i];

        if (c == '/' && i + 1 < length && text[i + 1] == '*') {
            out.push_back(text[i++]);
            out.push_back(text[i++]);
            while (i < length && !(text[i] == '*' && i + 1 < length && text[i + 1] == '/'))
                out.push_back(text[i++]);
            if (i < length) {
                out.push_back(text[i++]);
                if (i < length)
                    out.push_back(text[i++]);
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            UChar quote = c;

            out.push_back(text[i++]);
            while (i < length && text[i] != quote) {
                if (text[i] == '\\' && i + 1 < length)
                    out.push_back(text[i++]);
                out.push_back(text[i++]);
            }
            if (i < length)
                out.push_back(text[i++]);
            continue;
        }
        if (c == '{') {
            String prelude = stripCommentsFromSelector(String(&text[segmentStart], i - segmentStart));

            if (prelude.contains(":is(") || prelude.contains(":where(") || prelude.contains(":-webkit-any(")) {
                String rewritten = prelude;

                if (rewritten.contains(":-webkit-any("))
                    rewritten = normalizeAnyPseudo(rewritten);
                if (rewritten.contains(":not(") && (rewritten.contains(":is(") || rewritten.contains(":where(")))
                    rewritten = expandNotIsList(rewritten);
                if (rewritten.contains(":is(") || rewritten.contains(":where("))
                    rewritten = expandSelectorList(rewritten);

                for (unsigned k = 0; k < rewritten.length(); ++k)
                    out.push_back(rewritten[k]);
            } else {
                for (unsigned k = segmentStart; k < i; ++k)
                    out.push_back(text[k]);
            }

            out.push_back(text[i++]);

            String trimmed = prelude.stripWhiteSpace();
            bool groupRule = trimmed.startsWith("@media") || trimmed.startsWith("@supports") ||
                             trimmed.startsWith("@document") || trimmed.startsWith("@-webkit-document");

            blockStack.append(!groupRule);
            inDeclarations = !groupRule;
            segmentStart = i;
            continue;
        }
        if (c == '}') {
            out.push_back(text[i++]);
            if (!blockStack.isEmpty())
                blockStack.removeLast();
            inDeclarations = !blockStack.isEmpty() && blockStack.last();
            segmentStart = i;
            continue;
        }
        if (c == ';' && !inDeclarations) {
            /* At-rule without a block ('@import ...;'): copy it as it is. */
            for (unsigned k = segmentStart; k <= i; ++k)
                out.push_back(text[k]);
            ++i;
            segmentStart = i;
            continue;
        }
        if (inDeclarations)
            out.push_back(text[i]);
        ++i;
    }

    for (unsigned k = segmentStart; k < length; ++k)
        out.push_back(text[k]);

    return out.empty() ? css : String(&out[0], (unsigned)out.size());
}


/* ':nth-child(an+b)' and friends (Selectors 3).
 *
 * The 2008 grammar has no numeric pseudo-class argument (':lang' takes an
 * IDENT, ':not' a simple selector), so a rule using :nth-child() loses its
 * whole selector. Adding a production means regenerating the checked-in bison
 * parser; instead rewrite the pseudo into an ident the grammar already accepts:
 *
 *   :nth-child(an+b)        -> :-agb-nth-c-<hex an+b>
 *   :nth-of-type(an+b)      -> :-agb-nth-t-<hex an+b>
 *   :nth-last-child(an+b)   -> :-agb-nth-lc-<hex an+b>
 *   :nth-last-of-type(an+b) -> :-agb-nth-lt-<hex an+b>
 *   :only-child             -> :-agb-only-child
 *   :only-of-type           -> :-agb-only-of-type
 *
 * CSSSelector::extractPseudoType() decodes the hex into (a, b) and
 * CSSStyleSelector::checkSelector() compares sibling positions. Only rule
 * preludes are rewritten (never declarations, strings or comments). */
static String rewriteNthInPrelude(const String& prelude)
{
    static const struct {
        const char* name;
        const char* ident;
        bool hasArgument;
    } pseudos[] = {
        { "nth-last-of-type", ":-agb-nth-lt-", true },
        { "nth-last-child",   ":-agb-nth-lc-", true },
        { "nth-of-type",      ":-agb-nth-t-",  true },
        { "nth-child",        ":-agb-nth-c-",  true },
        { "only-of-type",     ":-agb-only-of-type", false },
        { "only-child",       ":-agb-only-child", false }
    };

    const UChar* text = prelude.characters();
    unsigned length = prelude.length();
    std::vector<UChar> out;
    unsigned i = 0;
    bool changed = false;

    out.reserve(length + 32);

    while (i < length) {
        UChar c = text[i];

        if (c == '"' || c == '\'') {
            UChar quote = c;

            out.push_back(text[i++]);
            while (i < length) {
                UChar ch = text[i];

                out.push_back(ch);
                ++i;
                if (ch == (UChar)92 && i < length)
                    out.push_back(text[i++]);
                else if (ch == quote)
                    break;
            }
            continue;
        }

        if (c == ':') {
            bool matched = false;

            for (unsigned p = 0; p < sizeof(pseudos) / sizeof(pseudos[0]) && !matched; ++p) {
                unsigned nameLen = (unsigned)strlen(pseudos[p].name);
                unsigned k = i + 1;

                if (k + nameLen > length)
                    continue;

                bool same = true;

                for (unsigned n = 0; n < nameLen; ++n) {
                    if (toASCIILower(text[k + n]) != (UChar)pseudos[p].name[n]) {
                        same = false;
                        break;
                    }
                }
                if (!same)
                    continue;

                unsigned after = k + nameLen;

                if (after < length && (isalnum(text[after]) || text[after] == '-' || text[after] == '_'))
                    continue;

                for (const char* q = pseudos[p].ident; *q; ++q)
                    out.push_back((UChar)*q);
                i = after;
                changed = true;
                matched = true;

                if (!pseudos[p].hasArgument)
                    break;

                if (i >= length || text[i] != '(')
                    break;

                unsigned close = i + 1;
                int depth = 1;

                while (close < length && depth) {
                    if (text[close] == '(') ++depth;
                    else if (text[close] == ')') --depth;
                    ++close;
                }
                if (depth != 0) {
                    /* Unbalanced: keep the rest verbatim (the rule will fail
                     * the grammar, same as before). */
                    i = after;
                    break;
                }

                static const char hex[] = "0123456789abcdef";

                for (unsigned h = i + 1; h + 1 < close; ++h) {
                    UChar ch = text[h];

                    out.push_back((UChar)hex[(ch >> 4) & 0xF]);
                    out.push_back((UChar)hex[ch & 0xF]);
                }
                i = close;
            }
            if (matched)
                continue;
        }

        out.push_back(text[i]);
        ++i;
    }

    return changed ? String(&out[0], (unsigned)out.size()) : prelude;
}

static String rewriteNthSelectors(const String& css, Document* doc)
{
    if (!css.contains("nth-child") && !css.contains("nth-of-type")
        && !css.contains("nth-last-child") && !css.contains("nth-last-of-type")
        && !css.contains("only-child") && !css.contains("only-of-type"))
        return css;

    const UChar* text = css.characters();
    unsigned length = css.length();
    std::vector<UChar> out;
    Vector<bool> blockStack;            /* true = the block holds declarations */
    bool inDeclarations = false;
    bool changed = false;
    unsigned segmentStart = 0;
    unsigned i = 0;

    out.reserve(length + 64);

    while (i < length) {
        UChar c = text[i];

        if (c == '/' && i + 1 < length && text[i + 1] == '*') {
            i += 2;
            while (i < length && !(text[i] == '*' && i + 1 < length && text[i + 1] == '/'))
                ++i;
            if (i < length)
                i += 2;
            continue;
        }

        if (c == '"' || c == '\'') {
            UChar quote = c;

            ++i;
            while (i < length) {
                if (text[i] == (UChar)92 && i + 1 < length)
                    i += 2;
                else if (text[i++] == quote)
                    break;
            }
            continue;
        }

        if (c == '{') {
            String prelude(&text[segmentStart], i - segmentStart);
            String trimmed = prelude.stripWhiteSpace();
            bool groupRule = trimmed.startsWith("@media") || trimmed.startsWith("@supports")
                          || trimmed.startsWith("@document") || trimmed.startsWith("@-webkit-document");

            String rewritten = inDeclarations ? prelude : rewriteNthInPrelude(prelude);

            if (rewritten != prelude)
                changed = true;
            for (unsigned k = 0; k < rewritten.length(); ++k)
                out.push_back(rewritten[k]);
            out.push_back(text[i++]);

            blockStack.append(!groupRule);
            inDeclarations = !groupRule;
            segmentStart = i;
            continue;
        }

        if (c == '}') {
            for (unsigned k = segmentStart; k < i; ++k)
                out.push_back(text[k]);
            out.push_back(text[i++]);

            if (!blockStack.isEmpty())
                blockStack.removeLast();
            inDeclarations = !blockStack.isEmpty() && blockStack.last();
            segmentStart = i;
            continue;
        }

        if (c == ';' && !inDeclarations) {
            for (unsigned k = segmentStart; k <= i; ++k)
                out.push_back(text[k]);
            ++i;
            segmentStart = i;
            continue;
        }

        ++i;
    }

    for (unsigned k = segmentStart; k < length; ++k)
        out.push_back(text[k]);

    if (changed && doc)
        doc->setUsesSiblingRules(true);

    return changed ? String(&out[0], (unsigned)out.size()) : css;
}

/* ---- Shadow DOM selector scope (issues #27) ----------------------------- *
 * The 2008 grammar knows neither :host nor ::slotted/::part, and unknown
 * pseudo selectors drop the whole rule. Express them with selectors the
 * existing matcher understands:
 *
 *   :host(<compound>)     -> :host<compound>
 *   ::slotted(<compound>) -> <compound>[data-agb-slotted]
 *   X::part(name)         -> X [part~="name"]
 *
 * The physical tree is host <- shadow content, and slotted light nodes are
 * moved next to their slot, so the part rewrite is a real descendant selector
 * (X < part) and slotted matches the light node itself via the marker. */
static String rewriteShadowScopedSelectors(const String& css, int shadowScope)
{
    if (shadowScope <= 0 && !css.contains("::part("))
        return css;
    if (shadowScope > 0 && !css.contains(":host") && !css.contains("::slotted("))
        return css;

    std::vector<UChar> out;
    const UChar* text = css.characters();
    unsigned i = 0;
    unsigned length = css.length();
    int braceDepth = 0;
    int parenDepth = 0;
    UChar quote = 0;
    unsigned compoundStart = 0;

    out.reserve(length + 32);

    while (i < length) {
        UChar c = text[i];

        if (quote) {
            out.push_back(c);
            if (c == quote)
                quote = 0;
            ++i;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
            out.push_back(c);
            ++i;
            continue;
        }
        if (c == '{') {
            ++braceDepth;
            out.push_back(c);
            ++i;
            compoundStart = (unsigned)out.size();
            continue;
        }
        if (c == '}') {
            if (braceDepth > 0)
                --braceDepth;
            out.push_back(c);
            ++i;
            compoundStart = (unsigned)out.size();
            continue;
        }

        if (braceDepth == 0) {
            if (c == '(')
                ++parenDepth;
            else if (c == ')' && parenDepth > 0)
                --parenDepth;

            if (parenDepth == 0 && (c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                                    c == ',' || c == '>' || c == '+' || c == '~')) {
                out.push_back(c);
                ++i;
                compoundStart = (unsigned)out.size();
                continue;
            }

            if (shadowScope > 0 && i + 6 <= length && css.substring(i, 6) == String(":host(")) {
                unsigned close = i + 6;
                int depth = 1;

                while (close < length) {
                    UChar d = text[close];

                    if (d == '(')
                        ++depth;
                    else if (d == ')') {
                        if (--depth == 0)
                            break;
                    }
                    ++close;
                }
                if (close < length) {
                    String inner = css.substring(i + 6, close - (i + 6)).stripWhiteSpace();
                    bool simple = !inner.isEmpty();
                    bool list = inner.contains(',');
                    unsigned k;

                    for (k = 0; k < inner.length(); ++k) {
                        UChar d = inner[k];

                        if (d == '\t' || d == '\n' || d == '\r' ||
                            d == '>' || d == '+' || d == '~' || d == ' ') {
                            simple = false;
                            list = false;
                            break;
                        }
                    }
                    if (simple) {
                        static const char hostText[] = ":host";

                        out.insert(out.end(), hostText, hostText + 5);
                        for (k = 0; k < inner.length(); ++k)
                            out.push_back(inner[k]);
                        i = close + 1;
                        compoundStart = (unsigned)out.size();
                        continue;
                    }
                    if (list) {
                        /* :host(.a, .b) -> :host:is(.a, .b); the :is() pass
                         * expands this into :host.a, :host.b. */
                        static const char hostIsText[] = ":host:is(";

                        out.insert(out.end(), hostIsText, hostIsText + 9);
                        for (k = 0; k < inner.length(); ++k)
                            out.push_back(inner[k]);
                        out.push_back(')');
                        i = close + 1;
                        compoundStart = (unsigned)out.size();
                        continue;
                    }
                }
            }

            if (shadowScope > 0 && i + 10 <= length &&
                css.substring(i, 10) == String("::slotted(")) {
                unsigned close = i + 10;
                int depth = 1;

                while (close < length) {
                    UChar d = text[close];

                    if (d == '(')
                        ++depth;
                    else if (d == ')') {
                        if (--depth == 0)
                            break;
                    }
                    ++close;
                }
                if (close < length) {
                    String arg = css.substring(i + 10, close - (i + 10)).stripWhiteSpace();
                    String expanded = arg.isEmpty() ? String("*") : arg;
                    static const char marker[] = "[data-agb-slotted]";
                    unsigned k;

                    out.resize(compoundStart);
                    if (expanded.contains(',')) {
                        static const char isOpen[] = ":is(";

                        out.insert(out.end(), isOpen, isOpen + 4);
                        for (k = 0; k < expanded.length(); ++k)
                            out.push_back(expanded[k]);
                        out.push_back(')');
                    } else {
                        for (k = 0; k < expanded.length(); ++k)
                            out.push_back(expanded[k]);
                    }
                    out.insert(out.end(), marker, marker + 18);
                    i = close + 1;
                    compoundStart = (unsigned)out.size();
                    continue;
                }
            }

            if (shadowScope == 0 && i + 7 <= length && css.substring(i, 7) == String("::part(")) {
                unsigned close = i + 7;
                int depth = 1;

                while (close < length) {
                    UChar d = text[close];

                    if (d == '(')
                        ++depth;
                    else if (d == ')') {
                        if (--depth == 0)
                            break;
                    }
                    ++close;
                }
                if (close < length) {
                    String name = css.substring(i + 7, close - (i + 7)).stripWhiteSpace();
                    bool needSpace = !out.empty() && out.back() != ' ' && out.back() != '\t' &&
                                     out.back() != '\n' && out.back() != '\r' && out.back() != '>' &&
                                     out.back() != '+' && out.back() != '~' && out.back() != ',';
                    static const char pre[] = "[part~=\"";
                    static const char post[] = "\"]";
                    unsigned k;

                    if (needSpace)
                        out.push_back(' ');
                    out.insert(out.end(), pre, pre + 8);
                    for (k = 0; k < name.length(); ++k)
                        out.push_back(name[k]);
                    out.insert(out.end(), post, post + 2);
                    i = close + 1;
                    compoundStart = (unsigned)out.size();
                    continue;
                }
            }
        }

        out.push_back(c);
        ++i;
    }

    if (out.empty())
        return css;
    return String(&out[0], (unsigned)out.size());
}

/* The media-query grammar requires a media type before the first expression
 * ('screen and (min-width: 1px)'). Modern pages write '@media (min-width: 1px)'
 * without one, which the grammar rejects - the whole block was dropped. Give it
 * the implied 'all and ' so those rules parse. */
static String rewriteBareMediaQueries(const String& css)
{
    if (!css.contains("@media"))
        return css;

    std::vector<UChar> out;
    const UChar* text = css.characters();
    unsigned i = 0;
    unsigned length = css.length();

    out.reserve(length + 16);

    while (i < length) {
        if (text[i] == '@' && i + 6 <= length && css.substring(i, 6) == String("@media")) {
            unsigned j = i + 6;

            out.insert(out.end(), text + i, text + j);

            while (j < length && (text[j] == ' ' || text[j] == '\t' || text[j] == '\n' || text[j] == '\r'))
                out.push_back(text[j++]);

            if (j < length && text[j] == '(') {
                static const char prefix[] = "all and ";
                out.insert(out.end(), prefix, prefix + 8);
            }

            i = j;
            continue;
        }

        out.push_back(text[i]);
        ++i;
    }

    return out.empty() ? css : String(&out[0], (unsigned)out.size());
}

static String charToString(UChar c)
{
    return String(&c, 1);
}


static bool isCssIdentChar(UChar c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '_' || c == '-' || c >= 0x80;
}

/* The tokenizer only accepts one leading '-' in an identifier, so '--x' never
 * arrives as a single IDENT and a custom property declaration cannot be
 * parsed. Rename '--x' to '-agb-x' up front (comments and strings are left
 * alone): definitions, var() references and the lookup table all agree on the
 * rewritten name. */
String CSSParser::rewriteCustomPropertyNames(const String& css)
{
    /* One growing buffer, then a single String: `out += String(c)` per character
     * made this quadratic, which turned a multi-megabyte stylesheet into tens
     * of seconds of memcpy (a real page hit 100% CPU for ~30s in parseSheet). */
    std::vector<UChar> out;
    const UChar* text = css.characters();
    unsigned i = 0;
    unsigned length = css.length();

    if (!css.contains("--"))
        return css;

    out.reserve(length + 16);

    while (i < length) {
        UChar c = text[i];

        if (c == '/' && i + 1 < length && text[i + 1] == '*') {
            unsigned end = i + 2;

            while (end + 1 < length && !(text[end] == '*' && text[end + 1] == '/'))
                ++end;
            end = (end + 1 < length) ? end + 2 : length;

            out.insert(out.end(), text + i, text + end);
            i = end;
            continue;
        }

        if (c == '"' || c == 39) {
            UChar quote = c;
            unsigned end = i + 1;

            while (end < length && text[end] != quote) {
                if (text[end] == '\\')
                    ++end;
                ++end;
            }
            end = (end < length) ? end + 1 : length;

            out.insert(out.end(), text + i, text + end);
            i = end;
            continue;
        }

        /* Only a token-initial '--' is a custom property name. A '--' inside
         * an identifier is part of a class/name: '.ds-button--l' must stay
         * '.ds-button--l', otherwise BEM-style class names (which is what real
         * design systems use) stop matching. */
        if (c == '-' && i + 2 < length && text[i + 1] == '-' && isCssIdentChar(text[i + 2])
            && (i == 0 || !isCssIdentChar(text[i - 1]))) {
            out.push_back('-');
            out.push_back('a');
            out.push_back('g');
            out.push_back('b');
            out.push_back('-');
            i += 2;
            continue;
        }

        out.push_back(c);
        ++i;
    }

    return out.empty() ? css : String(&out[0], (unsigned)out.size());
}

String CSSParser::rewriteCustomPropertyName(const String& name)
{
    if (!name.startsWith("--") || name.length() < 3)
        return name;

    return String("-agb-") + name.substring(2);
}

/* Turns the internal `-agb-x` spelling back into `--x`. Used when a resolved
 * value is handed back to a page (getComputedStyle of a custom property), so
 * authors see the name they wrote instead of the tokenizer's safe form. */
String CSSParser::restoreCustomPropertyNames(const String& css)
{
    if (!css.contains("-agb-"))
        return css;

    std::vector<UChar> out;
    const UChar* text = css.characters();
    unsigned i = 0;
    unsigned length = css.length();

    out.reserve(length);

    while (i < length) {
        UChar c = text[i];

        if (c == '/' && i + 1 < length && text[i + 1] == '*') {
            unsigned end = i + 2;

            while (end + 1 < length && !(text[end] == '*' && text[end + 1] == '/'))
                ++end;
            end = (end + 1 < length) ? end + 2 : length;

            out.insert(out.end(), text + i, text + end);
            i = end;
            continue;
        }

        if (c == '"' || c == 39) {
            UChar quote = c;
            unsigned end = i + 1;

            while (end < length && text[end] != quote) {
                if (text[end] == '\\')
                    ++end;
                ++end;
            }
            end = (end < length) ? end + 1 : length;

            out.insert(out.end(), text + i, text + end);
            i = end;
            continue;
        }

        /* `-agb-` only stands for `--` at a token start (the same rule the
         * rewrite applies in reverse); `.ds-button--agb-x` must stay as is. */
        if (c == '-' && i + 4 < length && text[i + 1] == 'a' && text[i + 2] == 'g'
            && text[i + 3] == 'b' && text[i + 4] == '-'
            && (i == 0 || !isCssIdentChar(text[i - 1]))) {
            out.push_back('-');
            out.push_back('-');
            i += 5;
            continue;
        }

        out.push_back(c);
        ++i;
    }

    return out.empty() ? css : String(&out[0], (unsigned)out.size());
}

static void appendCssNumber(String& out, double value){
    char buffer[64];

    if (value == (double)(long long)value)
        snprintf(buffer, sizeof(buffer), "%lld", (long long)value);
    else
        snprintf(buffer, sizeof(buffer), "%g", value);

    out += String(buffer);
}

static const char* cssUnitSuffix(int unit)
{
    switch (unit) {
    case CSSPrimitiveValue::CSS_PERCENTAGE: return "%";
    case CSSPrimitiveValue::CSS_EMS: return "em";
    case CSSPrimitiveValue::CSS_EXS: return "ex";
    case CSSPrimitiveValue::CSS_PX: return "px";
    case CSSPrimitiveValue::CSS_CM: return "cm";
    case CSSPrimitiveValue::CSS_MM: return "mm";
    case CSSPrimitiveValue::CSS_IN: return "in";
    case CSSPrimitiveValue::CSS_PT: return "pt";
    case CSSPrimitiveValue::CSS_PC: return "pc";
    case CSSPrimitiveValue::CSS_DEG: return "deg";
    case CSSPrimitiveValue::CSS_RAD: return "rad";
    case CSSPrimitiveValue::CSS_GRAD: return "grad";
    case CSSPrimitiveValue::CSS_MS: return "ms";
    case CSSPrimitiveValue::CSS_S: return "s";
    case CSSPrimitiveValue::CSS_HZ: return "Hz";
    case CSSPrimitiveValue::CSS_KHZ: return "kHz";
    default: return "";
    }
}

/* ---- rem lengths --------------------------------------------------------
 * `rem` is relative to the *root* element's font size, which a stylesheet
 * parse does not have (no style object exists yet). The 2008 grammar also has
 * no rem unit at all: `{num}{ident}` arrives as a CSS_DIMENSION token that
 * every length branch rejects, so the whole declaration was dropped. Every
 * Tailwind-style utility is this shape (`h-9{height:2.25rem}`,
 * `py-5{padding-top:1.25rem}`), which is why modern pages rendered their
 * images at natural size and lost their padding.
 *
 * Such declarations are kept as raw text (addRawValueProperty) and parsed
 * again per element by CSSStyleSelector::applyExpandedProperty(), where the
 * root font size is known; rewriteRemLengths() folds them to px there. This
 * is the same route font-relative calc() takes (hist-lessons R88).
 *
 * With rootPx <= 0 the text is left untouched and the return value only
 * reports whether a bare rem length is present. Strings, comments and url()
 * are copied verbatim. */
static bool rewriteRemLengths(const String& css, double rootPx, String& result)
{
    unsigned len = css.length();
    std::vector<UChar> out;
    bool found = false;

    out.reserve(len + 16);

    unsigned i = 0;
    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            while (i < len) {
                out.push_back(css[i]);
                if (css[i] == '*' && i + 1 < len && css[i + 1] == '/') {
                    out.push_back(css[i + 1]);
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }

        if (c == '"' || c == '\'') {
            UChar quote = c;
            out.push_back(c);
            ++i;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '\\' && i < len) {
                    out.push_back(css[i]);
                    ++i;
                } else if (d == quote) {
                    break;
                }
            }
            continue;
        }

        if ((c == 'u' || c == 'U') && i + 3 < len
            && (css[i + 1] == 'r' || css[i + 1] == 'R')
            && (css[i + 2] == 'l' || css[i + 2] == 'L') && css[i + 3] == '(') {
            int parens = 0;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '(') ++parens;
                else if (d == ')' && --parens == 0) break;
            }
            continue;
        }

        bool startsNumber = (c >= '0' && c <= '9')
            || (c == '.' && i + 1 < len && css[i + 1] >= '0' && css[i + 1] <= '9');
        bool startsSigned = (c == '-' || c == '+') && i + 1 < len
            && ((css[i + 1] >= '0' && css[i + 1] <= '9')
                || (css[i + 1] == '.' && i + 2 < len && css[i + 2] >= '0' && css[i + 2] <= '9'));

        if (startsNumber || startsSigned) {
            bool tokenStart = (i == 0)
                || (!isUnitChar(css[i - 1]) && css[i - 1] != '.' && css[i - 1] != '%');
            unsigned numberStart = i;

            if (startsSigned)
                ++i;
            while (i < len && ((css[i] >= '0' && css[i] <= '9') || css[i] == '.'))
                ++i;
            unsigned numberEnd = i;

            if (tokenStart && numberEnd > numberStart + (startsSigned ? 1u : 0u)
                && i + 3 <= len
                && toASCIILower(css[i]) == 'r' && toASCIILower(css[i + 1]) == 'e'
                && toASCIILower(css[i + 2]) == 'm'
                && (i + 3 == len || !isUnitChar(css[i + 3]))) {
                found = true;

                if (rootPx > 0) {
                    double number = css.substring(numberStart, numberEnd - numberStart)
                                       .deprecatedString().toDouble();
                    String px;

                    appendCssNumber(px, number * rootPx);
                    px += "px";
                    for (unsigned k = 0; k < px.length(); ++k)
                        out.push_back(px[k]);
                } else {
                    for (unsigned k = numberStart; k < i + 3; ++k)
                        out.push_back(css[k]);
                }
                i += 3;
                continue;
            }

            for (unsigned k = numberStart; k < numberEnd; ++k)
                out.push_back(css[k]);
            continue;
        }

        out.push_back(c);
        ++i;
    }

    result = out.empty() ? css : String(&out[0], (unsigned)out.size());
    return found;
}

/* The font size used for rem inside media queries. Unlike declarations (which
 * follow the root element's computed font size), a media query's rem is
 * relative to the *initial* font-size value, i.e. the CSS initial 16px; that
 * is also what Chrome answers, so responsive breakpoints line up. (The
 * engine's configurable default is 14px and only affects declarations, see
 * plan-roadmap P2.) */
static double initialMediaFontPx()
{
    return 16;
}

/* Rewrites rem lengths in `@media` preludes. The sheet is parsed as one text,
 * so the prelude is the only place where a rem would reach the media-query
 * parser instead of a declaration (declarations are folded per element, see
 * rewriteRemLengths()). The 2008 media-query grammar does not know the unit:
 * an unparseable dimension made the whole query match, which is why
 * `@media (min-width: 100rem)` was true on a 1100px viewport. Comments,
 * strings and the block bodies are left untouched. */
static String rewriteMediaQueryRem(const String& css, double initialFontPx)
{
    if (initialFontPx <= 0 || css.isEmpty())
        return css;

    unsigned len = css.length();
    std::vector<UChar> out;
    out.reserve(len + 16);

    unsigned i = 0;
    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            while (i < len) {
                out.push_back(css[i]);
                if (css[i] == '*' && i + 1 < len && css[i + 1] == '/') {
                    out.push_back(css[i + 1]);
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }

        if (c == '"' || c == '\'') {
            UChar quote = c;
            out.push_back(c);
            ++i;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '\\' && i < len) {
                    out.push_back(css[i]);
                    ++i;
                } else if (d == quote) {
                    break;
                }
            }
            continue;
        }

        if ((c == 'u' || c == 'U') && i + 3 < len
            && (css[i + 1] == 'r' || css[i + 1] == 'R')
            && (css[i + 2] == 'l' || css[i + 2] == 'L') && css[i + 3] == '(') {
            int parens = 0;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '(') ++parens;
                else if (d == ')' && --parens == 0) break;
            }
            continue;
        }

        bool isMedia = (c == '@') && i + 6 <= len
            && toASCIILower(css[i + 1]) == 'm' && toASCIILower(css[i + 2]) == 'e'
            && toASCIILower(css[i + 3]) == 'd' && toASCIILower(css[i + 4]) == 'i'
            && toASCIILower(css[i + 5]) == 'a'
            && (i + 6 == len || (!isUnitChar(css[i + 6]) && css[i + 6] != '-'));

        if (!isMedia) {
            out.push_back(c);
            ++i;
            continue;
        }

        unsigned preludeStart = i + 6;
        unsigned j = preludeStart;
        int parens = 0;

        while (j < len) {
            UChar d = css[j];

            if (d == '/' && j + 1 < len && css[j + 1] == '*') {
                j += 2;
                while (j + 1 < len && !(css[j] == '*' && css[j + 1] == '/'))
                    ++j;
                j = (j + 1 < len) ? j + 2 : len;
                continue;
            }
            if (d == '"' || d == '\'') {
                UChar quote = d;
                ++j;
                while (j < len) {
                    if (css[j] == '\\' && j + 1 < len)
                        j += 2;
                    else if (css[j] == quote) {
                        ++j;
                        break;
                    } else
                        ++j;
                }
                continue;
            }
            if (d == '(')
                ++parens;
            else if (d == ')') {
                if (parens)
                    --parens;
            } else if ((d == '{' || d == ';') && parens == 0)
                break;
            ++j;
        }

        for (unsigned k = i; k < preludeStart; ++k)
            out.push_back(css[k]);

        String prelude = css.substring(preludeStart, j - preludeStart);
        String folded;

        rewriteRemLengths(prelude, initialFontPx, folded);
        for (unsigned k = 0; k < folded.length(); ++k)
            out.push_back(folded[k]);

        if (j < len) {
            out.push_back(css[j]);
            ++j;
        }
        i = j;
    }

    return out.empty() ? css : String(&out[0], (unsigned)out.size());
}

/* True when a parsed value carries a bare rem length. DIMEN is
 * `{num}{ident}`, so the unit is the tail of the dimension's text. */
static bool valueListHasRemLength(ValueList* list);

static bool valueIsRemLength(const Value* value)
{
    if (!value)
        return false;

    if (value->unit == CSSPrimitiveValue::CSS_DIMENSION) {
        String text = domString(value->string).lower();

        if (text.length() < 4)
            return false;

        UChar beforeUnit = text[text.length() - 4];

        return text.substring(text.length() - 3) == "rem"
            && ((beforeUnit >= '0' && beforeUnit <= '9') || beforeUnit == '.');
    }

    if (value->unit == Value::QFunction && value->function)
        return valueListHasRemLength(value->function->args);

    return false;
}

static bool valueListHasRemLength(ValueList* list)
{
    if (!list)
        return false;

    for (unsigned i = 0; i < list->size(); ++i) {
        if (valueIsRemLength(list->valueAt(i)))
            return true;
    }

    return false;
}

String CSSParser::valueText(ValueList* list)
{
    String out;

    if (!list)
        return out;

    for (unsigned i = 0; i < list->size(); ++i) {
        Value* v = list->valueAt(i);

        if (!v)
            continue;

        /* Separators hug the token before them: `rgb(1, 2, 3)`, not
         * `rgb(1 , 2 , 3)` — the latter does not parse back as a colour, which
         * broke custom properties that chain through another variable. */
        if (v->unit == Value::Operator) {
            out += charToString((UChar)v->iValue);
        } else if (i)
            out += " ";

        if (v->unit == Value::Operator) {
            /* already emitted above */
        } else if (v->unit == Value::QFunction && v->function) {
            /* A function name already carries its '('. */
            out += domString(v->function->name);
            out += valueText(v->function->args);
            out += ")";
        } else if (v->unit == CSSPrimitiveValue::CSS_IDENT) {
            out += domString(v->string);
        } else if (v->unit == CSSPrimitiveValue::CSS_STRING) {
            out += "\"";
            out += domString(v->string);
            out += "\"";
        } else if (v->unit == CSSPrimitiveValue::CSS_URI) {
            out += "url(";
            out += domString(v->string);
            out += ")";
        } else if (v->unit == Value::Q_EMS) {
            appendCssNumber(out, v->fValue);
            out += "em";
        } else if (v->unit == CSSPrimitiveValue::CSS_RGBCOLOR) {
            /* Hex colours keep the digits in `string` (the '#' is a token of
             * its own); serializing them as a number produced garbage like
             * "1.15761e-311" in custom property values. */
            out += "#";
            out += domString(v->string);
        } else if (v->unit == CSSPrimitiveValue::CSS_DIMENSION) {
            /* "10px" arrives as one dimension token; its text is the value.
             * A unary '-' cannot be stored in fValue (DIMEN has none), so the
             * grammar keeps it in isInt and it has to be re-emitted here;
             * otherwise raw declarations (`margin: -1rem`) drop the sign. */
            if (v->isInt)
                out += "-";
            out += domString(v->string);
        } else if (v->unit == CSSPrimitiveValue::CSS_UNKNOWN) {
            /* Unicoderange and friends: nothing sensible to serialize. */
        } else {
            appendCssNumber(out, v->fValue);
            out += String(cssUnitSuffix(v->unit));
        }
    }

    return out;
}

bool CSSParser::hasVarFunction(ValueList* list)
{
    if (!list)
        return false;

    for (unsigned i = 0; i < list->size(); ++i) {
        Value* v = list->valueAt(i);

        if (!v || v->unit != Value::QFunction || !v->function)
            continue;

        {
            String name = domString(v->function->name).lower();

            if (name.startsWith(String("var(")) || hasVarFunction(v->function->args))
                return true;
        }
    }

    return false;
}

static String trimCopy(const String& text)
{
    unsigned begin = 0;
    unsigned end = text.length();

    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\n' || text[begin] == '\r'))
        ++begin;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\n' || text[end - 1] == '\r'))
        --end;

    return text.substring(begin, end - begin);
}

/* ---- color-mix() --------------------------------------------------------
 * WB's own controls use `color-mix(in srgb, var(--wb-bg-0) 62%, transparent)`
 * for tinted surfaces, borders and shadows. The 2008 grammar has no
 * color-mix() function, so declarations were dropped. Evaluate srgb (and
 * srgb-linear) mixes here; when a var() is still inside, defer the whole
 * expression through Document::addViewportCalc() (the same template mechanism
 * calc() with variables uses) so it is expanded per element at style time. */

static bool parseMixWholePercent(const String& text, double& value)
{
    String t = trimCopy(text);
    unsigned len = t.length();
    if (!len) return false;
    unsigned i = 0;
    bool digit = false;
    while (i < len && ((t[i] >= '0' && t[i] <= '9') || t[i] == '.')) {
        if (t[i] >= '0' && t[i] <= '9') digit = true;
        ++i;
    }
    if (!digit) return false;
    unsigned numEnd = i;
    while (i < len && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
    if (i >= len || t[i] != '%') return false;
    ++i;
    while (i < len && (t[i] == ' ' || t[i] == '\t' || t[i] == '\n' || t[i] == '\r')) ++i;
    if (i != len) return false;
    value = t.substring(0, numEnd).deprecatedString().toDouble();
    return true;
}

static bool parseMixHexColor(const String& hex, double rgba[4])
{
    unsigned len = hex.length();
    if (len != 3 && len != 4 && len != 6 && len != 8) return false;
    unsigned vals[8];
    for (unsigned i = 0; i < len; ++i) {
        UChar c = hex[i];
        int v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return false;
        vals[i] = (unsigned)v;
    }
    if (len == 3 || len == 4) {
        rgba[0] = (vals[0] * 17) / 255.0;
        rgba[1] = (vals[1] * 17) / 255.0;
        rgba[2] = (vals[2] * 17) / 255.0;
        rgba[3] = (len == 4) ? (vals[3] * 17) / 255.0 : 1.0;
    } else {
        rgba[0] = (vals[0] * 16 + vals[1]) / 255.0;
        rgba[1] = (vals[2] * 16 + vals[3]) / 255.0;
        rgba[2] = (vals[4] * 16 + vals[5]) / 255.0;
        rgba[3] = (len == 8) ? (vals[6] * 16 + vals[7]) / 255.0 : 1.0;
    }
    return true;
}

struct MixNamedColor { const char* name; unsigned rgb; double alpha; };

static bool parseMixNamedColor(const String& lowerName, double rgba[4])
{
    static const MixNamedColor table[] = {
        { "transparent", 0x000000, 0.0 }, { "black", 0x000000, 1.0 },
        { "white", 0xffffff, 1.0 }, { "red", 0xff0000, 1.0 },
        { "green", 0x008000, 1.0 }, { "blue", 0x0000ff, 1.0 },
        { "yellow", 0xffff00, 1.0 }, { "cyan", 0x00ffff, 1.0 },
        { "aqua", 0x00ffff, 1.0 }, { "magenta", 0xff00ff, 1.0 },
        { "fuchsia", 0xff00ff, 1.0 }, { "gray", 0x808080, 1.0 },
        { "grey", 0x808080, 1.0 }, { "silver", 0xc0c0c0, 1.0 },
        { "maroon", 0x800000, 1.0 }, { "olive", 0x808000, 1.0 },
        { "lime", 0x00ff00, 1.0 }, { "teal", 0x008080, 1.0 },
        { "navy", 0x000080, 1.0 }, { "purple", 0x800080, 1.0 },
        { "orange", 0xffa500, 1.0 }, { "pink", 0xffc0cb, 1.0 },
        { "brown", 0xa52a2a, 1.0 }, { "gold", 0xffd700, 1.0 },
        { "indigo", 0x4b0082, 1.0 }, { "violet", 0xee82ee, 1.0 },
        { "coral", 0xff7f50, 1.0 }, { "crimson", 0xdc143c, 1.0 },
        { "tomato", 0xff6347, 1.0 }, { "salmon", 0xfa8072, 1.0 },
        { "khaki", 0xf0e68c, 1.0 }, { "beige", 0xf5f5dc, 1.0 },
        { "ivory", 0xfffff0, 1.0 }, { "lavender", 0xe6e6fa, 1.0 },
        { "wheat", 0xf5deb3, 1.0 }, { "tan", 0xd2b48c, 1.0 },
        { "chocolate", 0xd2691e, 1.0 }, { "firebrick", 0xb22222, 1.0 },
        { "darkred", 0x8b0000, 1.0 }, { "darkgreen", 0x006400, 1.0 },
        { "darkblue", 0x00008b, 1.0 }, { "darkgray", 0xa9a9a9, 1.0 },
        { "darkgrey", 0xa9a9a9, 1.0 }, { "lightgray", 0xd3d3d3, 1.0 },
        { "lightgrey", 0xd3d3d3, 1.0 }, { "whitesmoke", 0xf5f5f5, 1.0 }
    };
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
        if (lowerName == String(table[i].name)) {
            unsigned rgb = table[i].rgb;
            rgba[0] = ((rgb >> 16) & 0xff) / 255.0;
            rgba[1] = ((rgb >> 8) & 0xff) / 255.0;
            rgba[2] = (rgb & 0xff) / 255.0;
            rgba[3] = table[i].alpha;
            return true;
        }
    }
    return false;
}

static bool parseMixColorFunction(const String& func, const String& inner, double rgba[4])
{
    /* rgb()/rgba(): comma or whitespace separated, optional / alpha. */
    std::vector<String> tokens;
    unsigned start = 0;
    unsigned len = inner.length();
    for (unsigned i = 0; i <= len; ++i) {
        UChar c = (i < len) ? inner[i] : (UChar)' ';
        bool sep = (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' || c == '/');
        if (sep) {
            if (i > start)
                tokens.push_back(inner.substring(start, i - start));
            start = i + 1;
        }
    }
    if (tokens.size() < 3 || tokens.size() > 4) return false;
    for (unsigned k = 0; k < 3; ++k) {
        String tok = tokens[k];
        bool percent = tok.length() > 0 && tok[tok.length() - 1] == '%';
        String num = percent ? tok.substring(0, tok.length() - 1) : tok;
        double v = num.deprecatedString().toDouble();
        v = percent ? (v / 100.0) : (v / 255.0);
        if (v < 0) v = 0;
        if (v > 1) v = 1;
        rgba[k] = v;
    }
    rgba[3] = 1.0;
    if (tokens.size() == 4) {
        String tok = tokens[3];
        bool percent = tok.length() > 0 && tok[tok.length() - 1] == '%';
        String num = percent ? tok.substring(0, tok.length() - 1) : tok;
        double a = num.deprecatedString().toDouble();
        if (percent) a /= 100.0;
        if (a < 0) a = 0;
        if (a > 1) a = 1;
        rgba[3] = a;
    }
    (void)func;
    return true;
}

/* Parses one <color> [<percentage>]? argument of color-mix(). */
static bool parseMixColorArgument(const String& raw, double rgba[4], double& pct, bool& hasPct)
{
    String s = trimCopy(raw);
    hasPct = false;
    pct = 0;
    if (s.isEmpty()) return false;

    /* Leading percentage form: `30% red`. */
    {
        unsigned i = 0, len = s.length();
        bool digit = false;
        while (i < len && ((s[i] >= '0' && s[i] <= '9') || s[i] == '.')) {
            if (s[i] >= '0' && s[i] <= '9') digit = true;
            ++i;
        }
        if (digit) {
            unsigned numEnd = i;
            unsigned j = i;
            while (j < len && (s[j] == ' ' || s[j] == '\t' || s[j] == '\n' || s[j] == '\r')) ++j;
            if (j < len && s[j] == '%') {
                pct = s.substring(0, numEnd).deprecatedString().toDouble();
                hasPct = true;
                s = trimCopy(s.substring(j + 1));
                if (s.isEmpty()) return false;
            }
        }
    }

    unsigned len = s.length();
    unsigned pos = 0;
    if (s[0] == '#') {
        unsigned j = 1;
        while (j < len && ((s[j] >= '0' && s[j] <= '9') || (s[j] >= 'a' && s[j] <= 'f')
                           || (s[j] >= 'A' && s[j] <= 'F'))) ++j;
        String hex = s.substring(1, j - 1);
        if (!parseMixHexColor(hex, rgba)) return false;
        pos = j;
    } else {
        UChar c0 = s[0];
        if (!((c0 >= 'a' && c0 <= 'z') || (c0 >= 'A' && c0 <= 'Z'))) return false;
        unsigned j = 0;
        while (j < len && ((s[j] >= 'a' && s[j] <= 'z') || (s[j] >= 'A' && s[j] <= 'Z')
                           || s[j] == '-')) ++j;
        String ident = s.substring(0, j);
        String lowerIdent = ident.lower();
        if (j < len && s[j] == '(') {
            if (lowerIdent != String("rgb") && lowerIdent != String("rgba"))
                return false;
            unsigned close = j + 1;
            int depth = 1;
            while (close < len && depth) {
                if (s[close] == '(') ++depth;
                else if (s[close] == ')') --depth;
                ++close;
            }
            if (depth) return false;
            String inner = s.substring(j + 1, close - 1 - (j + 1));
            if (!parseMixColorFunction(lowerIdent, inner, rgba)) return false;
            pos = close;
        } else {
            if (!parseMixNamedColor(lowerIdent, rgba)) return false;
            pos = j;
        }
    }

    String rest = trimCopy(s.substring(pos));
    if (!rest.isEmpty()) {
        if (hasPct) return false;
        if (!parseMixWholePercent(rest, pct)) return false;
        hasPct = true;
    }
    return true;
}

static double mixLinearToSrgb(double v)
{
    if (v <= 0.0031308) return 12.92 * v;
    return 1.055 * pow(v, 1.0 / 2.4) - 0.055;
}

static double mixSrgbToLinear(double v)
{
    if (v <= 0.04045) return v / 12.92;
    return pow((v + 0.055) / 1.055, 2.4);
}

/* Evaluates a whole `color-mix(...)` call; returns false when unsupported or
 * malformed (the declaration is then left for the parser to drop). */
static bool evaluateColorMix(const String& span, String& result)
{
    unsigned open = 0;
    while (open < span.length() && span[open] != '(') ++open;
    if (open == 0 || open + 1 >= span.length()) return false;
    String inner = span.substring(open + 1, span.length() - open - 2);

    std::vector<String> parts;
    unsigned start = 0;
    int depth = 0;
    for (unsigned i = 0; i <= inner.length(); ++i) {
        UChar c = (i < inner.length()) ? inner[i] : (UChar)',';
        if (c == '(') ++depth;
        else if (c == ')') { if (depth) --depth; }
        else if (c == ',' && depth == 0) {
            parts.push_back(trimCopy(inner.substring(start, i - start)));
            start = i + 1;
        }
    }
    if (parts.size() != 3) return false;

    String space = trimCopy(parts[0]).lower();
    if (!space.startsWith(String("in "))) return false;
    String cs = trimCopy(space.substring(3));
    bool linear = false;
    if (cs == String("srgb")) linear = false;
    else if (cs == String("srgb-linear")) linear = true;
    else return false;

    double c1[4], c2[4], p1 = 0, p2 = 0;
    bool has1 = false, has2 = false;
    if (!parseMixColorArgument(parts[1], c1, p1, has1)) return false;
    if (!parseMixColorArgument(parts[2], c2, p2, has2)) return false;

    if (!has1 && !has2) { p1 = 50; p2 = 50; }
    else if (!has1) p1 = 100 - p2;
    else if (!has2) p2 = 100 - p1;

    if (p1 < 0) p1 = 0;
    if (p2 < 0) p2 = 0;
    double sum = p1 + p2;
    if (sum <= 0) {
        result = String("rgba(0, 0, 0, 0)");
        return true;
    }
    double w1 = p1 / sum;
    double w2 = p2 / sum;
    double alphaMult = (sum < 100.0) ? (sum / 100.0) : 1.0;

    double a = w1 * c1[3] + w2 * c2[3];
    double out[3];
    for (int k = 0; k < 3; ++k) {
        double v1 = c1[k], v2 = c2[k];
        if (linear) {
            v1 = mixSrgbToLinear(v1);
            v2 = mixSrgbToLinear(v2);
        }
        double premul = v1 * c1[3] * w1 + v2 * c2[3] * w2;
        double v = (a > 0) ? (premul / a) : 0.0;
        if (linear)
            v = mixLinearToSrgb(v);
        if (v < 0) v = 0;
        if (v > 1) v = 1;
        out[k] = v;
    }
    a *= alphaMult;
    if (a < 0) a = 0;
    if (a > 1) a = 1;

    int R = (int)(out[0] * 255.0 + 0.5);
    int G = (int)(out[1] * 255.0 + 0.5);
    int B = (int)(out[2] * 255.0 + 0.5);
    result = String::format("rgba(%d, %d, %d, %.4f)", R, G, B, a);
    return true;
}

static String rewriteColorMix(const String& css, bool valueOnly, Document* doc)
{
    if (!css.contains("color-mix"))
        return css;

    unsigned len = css.length();
    std::vector<UChar> out;
    out.reserve(len + 32);
    unsigned depth = 0;
    bool inDecl = valueOnly;
    bool changed = false;
    unsigned i = 0;

    while (i < len) {
        UChar c = css[i];

        if (c == '/' && i + 1 < len && css[i + 1] == '*') {
            while (i < len) {
                out.push_back(css[i]);
                if (css[i] == '*' && i + 1 < len && css[i + 1] == '/') {
                    out.push_back(css[i + 1]);
                    i += 2;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            UChar quote = c;
            out.push_back(c);
            ++i;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == (UChar)92 && i < len) {
                    out.push_back(css[i]);
                    ++i;
                } else if (d == quote) {
                    break;
                }
            }
            continue;
        }
        if ((c == 'u' || c == 'U') && i + 3 < len
            && toASCIILower(css[i + 1]) == 'r' && toASCIILower(css[i + 2]) == 'l'
            && css[i + 3] == '(') {
            int parens = 0;
            while (i < len) {
                UChar d = css[i];
                out.push_back(d);
                ++i;
                if (d == '(') ++parens;
                else if (d == ')' && --parens == 0) break;
            }
            continue;
        }
        if (c == '{') { ++depth; inDecl = false; out.push_back(c); ++i; continue; }
        if (c == '}') { if (depth) --depth; inDecl = false; out.push_back(c); ++i; continue; }
        if (c == ';') { inDecl = false; out.push_back(c); ++i; continue; }
        if (c == ':' && depth > 0) { inDecl = true; out.push_back(c); ++i; continue; }

        if (inDecl && i + 10 <= len && toASCIILower(css[i]) == 'c'
            && toASCIILower(css[i + 1]) == 'o' && toASCIILower(css[i + 2]) == 'l'
            && toASCIILower(css[i + 3]) == 'o' && toASCIILower(css[i + 4]) == 'r'
            && css[i + 5] == '-' && toASCIILower(css[i + 6]) == 'm'
            && toASCIILower(css[i + 7]) == 'i' && toASCIILower(css[i + 8]) == 'x'
            && css[i + 9] == '(') {
            unsigned end = i + 10;
            int parens = 1;
            while (end < len && parens) {
                UChar d = css[end];
                if (d == '"' || d == '\'') {
                    UChar quote = d;
                    ++end;
                    while (end < len) {
                        if (css[end] == (UChar)92 && end + 1 < len) end += 2;
                        else if (css[end++] == quote) break;
                    }
                    continue;
                }
                if (d == '(') ++parens;
                else if (d == ')') --parens;
                ++end;
            }
            if (!parens) {
                String span = css.substring(i, end - i);
                if (spanContainsVar(span)) {
                    if (doc) {
                        String name = doc->addViewportCalc(span);
                        String repl = "var(";
                        repl += name;
                        repl += ")";
                        for (unsigned k = 0; k < repl.length(); ++k)
                            out.push_back(repl[k]);
                        changed = true;
                        i = end;
                        continue;
                    }
                    for (unsigned k = i; k < end; ++k) out.push_back(css[k]);
                    i = end;
                    continue;
                }
                String evaluated;
                if (evaluateColorMix(span, evaluated)) {
                    for (unsigned k = 0; k < evaluated.length(); ++k)
                        out.push_back(evaluated[k]);
                    changed = true;
                    i = end;
                    continue;
                }
                for (unsigned k = i; k < end; ++k) out.push_back(css[k]);
                i = end;
                continue;
            }
        }

        out.push_back(c);
        ++i;
    }

    if (!changed) return css;
    return String(&out[0], (unsigned)out.size());
}

/* One pass over var(--x[, fallback]) using the custom properties of one
 * element. `invalid` is set when a variable is unknown and has no fallback
 * (the declaration is then invalid at computed-value time). */
static String expandVariablesOnce(const String& text, WebCore::StyleCustomPropertyData* properties, bool& invalid)
{
    String out;
    unsigned i = 0;

    while (i < text.length()) {
        if (text[i] == 'v' && i + 4 <= text.length() && text.substring(i, 4) == String("var(")) {
            unsigned depth = 0;
            unsigned j = i + 4;
            unsigned comma = 0;
            bool found = false;

            for (; j < text.length(); ++j) {
                if (text[j] == '(')
                    ++depth;
                else if (text[j] == ')') {
                    if (!depth) {
                        found = true;
                        break;
                    }
                    --depth;
                } else if (text[j] == ',' && !depth && !comma)
                    comma = j;
            }

            if (!found) {
                /* Malformed: let the value parser judge it. */
                out += charToString(text[i]);
                ++i;
                continue;
            }

            {
                String name = trimCopy(text.substring(i + 4, (comma ? comma : j) - (i + 4)));
                String value;

                /* The resolved map is keyed by the tokenizer-safe name; accept
                 * the author spelling too (inline `--x: var(--y)` stores the
                 * value as given unless the declaration went through a sheet). */
                if (properties)
                    value = properties->getProperty(CSSParser::rewriteCustomPropertyName(name));

                if (value.isEmpty()) {
                    if (!comma) {
                        invalid = true;
                        return String();
                    }

                    value = trimCopy(text.substring(comma + 1, j - comma - 1));
                }

                out += value;
            }

            i = j + 1;
            continue;
        }

        out += charToString(text[i]);
        ++i;
    }

    return out;
}

/* Replaces var(--x[, fallback]) with the value of --x, recursively (a custom
 * property may reference another one). Returns a null String when a variable is
 * unknown and has no fallback: the declaration must be ignored. */
String CSSParser::expandVariables(const String& text, StyleCustomPropertyData* properties)
{
    String current = text;

    for (int depth = 0; depth < 16; ++depth) {
        if (!current.contains("var("))
            return current;

        {
            bool invalid = false;
            String next = expandVariablesOnce(current, properties, invalid);

            if (invalid)
                return String();

            current = next;
        }
    }

    return String();
}

void CSSParser::appendProperties(CSSParser& other)
{
    for (int i = 0; i < other.numParsedProperties; ++i) {
        CSSProperty* property = other.parsedProperties[i];

        if (!property)
            continue;

        {
            CSSValue* value = property->value();

            /* addProperty adopts its PassRefPtr: take our own reference. */
            if (value)
                value->ref();

            addProperty(property->id(), value, property->isImportant());
        }
    }

    other.clearProperties();
}

bool CSSParser::parseExpandedValue(int propId, const String& text, bool important)
{
    CSSParser sub(strict);
    CSSParser* old = currentParser;

    sub.styleElement = styleElement;
    sub.id = propId;
    sub.important = important;
    sub.setupParser("@-webkit-value{", foldCalcConstants(rewriteCustomPropertyNames(rewriteViewportUnits(rewriteColorMix(rewriteHexAlphaColors(rewriteEnvFunctions(text), true), true, document()), document()))), "} ");

    currentParser = &sub;
    cssyyparse(&sub);
    currentParser = old;

    if (!sub.numParsedProperties)
        return false;

    appendProperties(sub);
    return true;
}

/* Does any calc() in `css` use a font-relative unit? Those cannot be folded
 * without the element's font size (see foldCalcConstants). */
static bool hasFontRelativeCalc(const String& css)
{
    const UChar* text = css.characters();
    unsigned length = css.length();

    for (unsigned i = 0; i + 5 <= length; ++i) {
        if (!(text[i] == 'c' && text[i + 1] == 'a' && text[i + 2] == 'l'
              && text[i + 3] == 'c' && text[i + 4] == '('))
            continue;

        unsigned depth = 0;

        for (unsigned j = i + 5; j < length; ++j) {
            if (text[j] == '(')
                ++depth;
            else if (text[j] == ')') {
                if (!depth)
                    break;
                --depth;
            } else if (text[j] >= '0' && text[j] <= '9') {
                unsigned k = j + 1;

                while (k < length && ((text[k] >= '0' && text[k] <= '9') || text[k] == '.'))
                    ++k;

                if (k + 2 <= length) {
                    String unit(text + k, 2);

                    if (unit == "em" || unit == "ex" || unit == "ch")
                        return true;
                }
                if (k + 3 <= length && String(text + k, 3) == "rem")
                    return true;
            }
        }
    }

    return false;
}

bool CSSParser::parseValue(CSSMutableStyleDeclaration *declaration, int _id, const String &string, bool _important)
{
    styleElement = declaration->stylesheet();

    {
        String preText = rewriteEnvFunctions(string);
        preText = rewriteHexAlphaColors(preText, true);
        preText = rewriteColorMix(preText, true, document());
        preText = rewriteViewportUnits(preText, document());
        preText = rewriteCustomPropertyNames(preText);
        String text = foldCalcConstants(preText, m_valueFontPx, m_valueRootFontPx);

        /* Fold bare rem lengths when the root font size is available (the
         * per-element pass and inline styles do know it). A stylesheet parse
         * keeps the text raw below. */
        String remFolded;
        bool hasRem = rewriteRemLengths(text, m_valueRootFontPx, remFolded);
        if (m_valueRootFontPx > 0)
            text = remFolded;

        /* `calc(100% - 1em)` needs the element's font size, which a stylesheet
         * parse does not have; keep the declaration so the per-element pass
         * (CSSStyleSelector::applyExpandedProperty) can fold it with the style
         * in hand. Without this the grammar dropped the whole declaration and
         * the element fell back to `none` (hist-lessons R88). */
        if (text.contains("calc(") && hasFontRelativeCalc(text) && m_valueFontPx <= 0) {
            addRawValueProperty(_id, text, String(), _important);
            declaration->addParsedProperties(parsedProperties, numParsedProperties);
            clearProperties();
            return true;
        }

        /* A bare rem length needs the root font size, which a stylesheet parse
         * does not have: keep the raw text now, fold it per element (see
         * rewriteRemLengths()). */
        if (hasRem && m_valueRootFontPx <= 0) {
            addRawValueProperty(_id, text, String(), _important);
            declaration->addParsedProperties(parsedProperties, numParsedProperties);
            clearProperties();
            return true;
        }

        if (text.contains("var(")) {
            /* The variables are only known once the cascade at the element is
             * resolved, so keep the text and let CSSStyleSelector expand it.
             * The property still has to reach the declaration: inline styles
             * (el.style.x = 'var(--y)') go through here, not the grammar.
             * Once expanded we are called again with the var-free text, and
             * foldCalcConstants() above can then fold the resulting calc(). */
            addRawValueProperty(_id, text, String(), _important);
            declaration->addParsedProperties(parsedProperties, numParsedProperties);
            clearProperties();
            return true;
        }

        /* Grid tracks need a richer value grammar than CSSValue supports
         * (`fr`, repeat(), minmax(), auto-fill). Keep the expanded text and
         * let RenderGrid interpret it at layout time. */
        if (_id == CSS_PROP_GRID_TEMPLATE_COLUMNS || _id == CSS_PROP_GRID_TEMPLATE_ROWS
            || _id == CSS_PROP_GRID_AUTO_ROWS || _id == CSS_PROP_GRID_AUTO_COLUMNS
            || _id == CSS_PROP_GRID_COLUMN || _id == CSS_PROP_GRID_ROW) {
            addProperty(_id, new CSSPrimitiveValue(text, CSSPrimitiveValue::CSS_STRING), _important);
            declaration->addParsedProperties(parsedProperties, numParsedProperties);
            clearProperties();
            return true;
        }

        setupParser("@-webkit-value{", text, "} ");
    }

    id = _id;
    important = _important;
    
    CSSParser* old = currentParser;
    currentParser = this;
    cssyyparse(this);
    currentParser = old;
    
    rule = 0;

    bool ok = false;
    if (numParsedProperties) {
        ok = true;
        declaration->addParsedProperties(parsedProperties, numParsedProperties);
        clearProperties();
    }

    return ok;
}

// color will only be changed when string contains a valid css color, making it
// possible to set up a default color.
bool CSSParser::parseColor(RGBA32& color, const String &string, bool strict)
{
    color = 0;
    CSSParser parser(true);

    // First try creating a color specified by name or the "#" syntax.
    if (!parser.parseColor(string, color, strict)) {
        RefPtr<CSSMutableStyleDeclaration>dummyStyleDeclaration = new CSSMutableStyleDeclaration;

        // Now try to create a color from the rgb() or rgba() syntax.
        if (parser.parseColor(dummyStyleDeclaration.get(), string)) {
            CSSValue* value = parser.parsedProperties[0]->value();
            if (value->cssValueType() == CSSValue::CSS_PRIMITIVE_VALUE) {
                CSSPrimitiveValue *primitiveValue = static_cast<CSSPrimitiveValue *>(value);
                color = primitiveValue->getRGBColorValue();
            }
        } else
            return false;
    }

    return true;
}

bool CSSParser::parseColor(CSSMutableStyleDeclaration *declaration, const String &string)
{
    styleElement = declaration->stylesheet();

    setupParser("@-webkit-decls{color:", string, "} ");

    CSSParser* old = currentParser;
    currentParser = this;
    cssyyparse(this);
    currentParser = old;

    rule = 0;

    bool ok = false;
    if (numParsedProperties && parsedProperties[0]->m_id == CSS_PROP_COLOR)
        ok = true;

    return ok;
}

bool CSSParser::parseDeclaration(CSSMutableStyleDeclaration *declaration, const String &string)
{
    styleElement = declaration->stylesheet();

    String declText = foldCalcConstants(rewriteCustomPropertyNames(rewriteViewportUnits(rewriteColorMix(rewriteHexAlphaColors(rewriteEnvFunctions(string), true), true, document()), document())));
    setupParser("@-webkit-decls{", declText, "} ");

    CSSParser* old = currentParser;
    currentParser = this;
    cssyyparse(this);
    currentParser = old;

    rule = 0;

    bool ok = false;
    if (numParsedProperties) {
        ok = true;
        declaration->addParsedProperties(parsedProperties, numParsedProperties);
        clearProperties();
    }

    return ok;
}

bool CSSParser::parseMediaQuery(MediaList* queries, const String& string)
{
    if (string.isEmpty() || string.isNull()) {
        return true;
    }

    mediaQuery = 0;
    // can't use { because tokenizer state switches from mediaquery to initial state when it sees { token.
    // instead insert one " " (which is WHITESPACE in CSSGrammar.y)
    {
        /* A media attribute that starts with an expression has no type; the
         * grammar needs one (same reason as rewriteBareMediaQueries). */
        String text = string;
        unsigned begin = 0;

        while (begin < text.length() && (text[begin] == ' ' || text[begin] == '\t'))
            ++begin;

        if (begin < text.length() && text[begin] == '(')
            text = String("all and ") + text.substring(begin);

        /* rem in a media query is relative to the initial font size (not the
         * root element's), and the 2008 media-query grammar has no rem unit:
         * an unparseable dimension used to make the whole query match.
         * Fold it before the grammar sees it (stylesheet @media goes through
         * rewriteMediaQueryRem() instead; this is the matchMedia()/media
         * attribute path). */
        String folded;

        rewriteRemLengths(text, initialMediaFontPx(), folded);
        text = folded;

        setupParser("@-webkit-mediaquery ", text, "} ");
    }

    CSSParser* old = currentParser;
    currentParser = this;
    cssyyparse(this);
    currentParser = old;

    bool ok = false;
    if (mediaQuery) {
        ok = true;
        queries->appendMediaQuery(mediaQuery);
        mediaQuery = 0;
    }

    return ok;
}


void CSSParser::addProperty(int propId, PassRefPtr<CSSValue> value, bool important)
{
    CSSProperty *prop = new CSSProperty(propId, value, important, m_currentShorthand, m_implicitShorthand);
    if (numParsedProperties >= maxParsedProperties) {
        maxParsedProperties += 32;
        parsedProperties = (CSSProperty **)fastRealloc(parsedProperties,
                                                       maxParsedProperties*sizeof(CSSProperty *));
    }
    parsedProperties[numParsedProperties++] = prop;
}

/* Records a declaration whose value still needs the element's custom
 * properties: '--x: value' (customName set) or 'prop: ... var(...) ...'
 * (rawValue set). The placeholder value is never applied. */
void CSSParser::addRawValueProperty(int propId, const String& rawValue, const String& customName, bool important)
{
    addProperty(propId, new CSSPrimitiveValue(), important);

    if (numParsedProperties) {
        CSSProperty* property = parsedProperties[numParsedProperties - 1];

        property->setRawValue(rawValue);
        property->setCustomName(customName);
    }
}

void CSSParser::rollbackLastProperties(int num)
{
    ASSERT(num >= 0);
    ASSERT(numParsedProperties >= num);

    for (int i = 0; i < num; ++i)
        delete parsedProperties[--numParsedProperties];
}

void CSSParser::clearProperties()
{
    for (int i = 0; i < numParsedProperties; i++)
        delete parsedProperties[i];
    numParsedProperties = 0;
}

Document *CSSParser::document() const
{
    if (m_valueDocument)
        return m_valueDocument;

    /* parseValue() also runs for var()-expanded declarations, where there is
     * no style element attached (crash: StyleBase::parent on null). */
    if (!styleElement)
        return 0;

    StyleBase *root = styleElement;
    Document *doc = 0;
    while (root->parent())
        root = root->parent();
    if (root->isCSSStyleSheet())
        doc = static_cast<CSSStyleSheet*>(root)->doc();
    return doc;
}

bool CSSParser::validUnit(Value* value, Units unitflags, bool strict)
{
    if (unitflags & FNonNeg && value->fValue < 0)
        return false;

    bool b = false;
    switch(value->unit) {
    case CSSPrimitiveValue::CSS_NUMBER:
        b = (unitflags & FNumber)?true:false;
        if (!b && ((unitflags & FLength) && (value->fValue == 0 || !strict))) {
            value->unit = CSSPrimitiveValue::CSS_PX;
            b = true;
        }
        if (!b && (unitflags & FInteger) && value->isInt)
            b = true;
        break;
    case CSSPrimitiveValue::CSS_PERCENTAGE:
        b = (unitflags & FPercent)?true:false;
        break;
    case CSSPrimitiveValue::CSS_CALC_LENGTH:
        b = (unitflags & (FLength | FPercent)) ? true : false;
        break;
    case Value::Q_EMS:
    case CSSPrimitiveValue::CSS_EMS:
    case CSSPrimitiveValue::CSS_EXS:
    case CSSPrimitiveValue::CSS_PX:
    case CSSPrimitiveValue::CSS_CM:
    case CSSPrimitiveValue::CSS_MM:
    case CSSPrimitiveValue::CSS_IN:
    case CSSPrimitiveValue::CSS_PT:
    case CSSPrimitiveValue::CSS_PC:
        b = (unitflags & FLength)?true:false;
        break;
    case CSSPrimitiveValue::CSS_MS:
    case CSSPrimitiveValue::CSS_S:
        b = (unitflags & FTime)?true:false;
        break;
    case CSSPrimitiveValue::CSS_DEG:
    case CSSPrimitiveValue::CSS_RAD:
    case CSSPrimitiveValue::CSS_GRAD:
        b = (unitflags & FAngle)?true:false;
        break;
    case CSSPrimitiveValue::CSS_HZ:
    case CSSPrimitiveValue::CSS_KHZ:
    case CSSPrimitiveValue::CSS_DIMENSION:
    default:
        break;
    }
    return b;
}

static int unitFromString(Value* value)
{
    if (value->unit != CSSPrimitiveValue::CSS_IDENT || value->id)
        return 0;

    String str = domString(value->string);
    if (str == "em")
        return CSSPrimitiveValue::CSS_EMS;
    if (str == "ex")
        return CSSPrimitiveValue::CSS_EXS;
    if (str == "px")
        return CSSPrimitiveValue::CSS_PX;
    if (str == "cm")
        return CSSPrimitiveValue::CSS_CM;
    if (str == "mm")
        return CSSPrimitiveValue::CSS_MM;
    if (str == "in")
        return CSSPrimitiveValue::CSS_IN;
    if (str == "pt")
        return CSSPrimitiveValue::CSS_PT;
    if (str == "pc")
        return CSSPrimitiveValue::CSS_PC;
    if (str == "deg")
        return CSSPrimitiveValue::CSS_DEG;
    if (str == "rad")
        return CSSPrimitiveValue::CSS_RAD;
    if (str == "grad")
        return CSSPrimitiveValue::CSS_GRAD;
    if (str == "ms")
        return CSSPrimitiveValue::CSS_MS;
    if (str == "s")
        return CSSPrimitiveValue::CSS_S;
    if (str == "Hz")
        return CSSPrimitiveValue::CSS_HZ;
    if (str == "kHz")
        return CSSPrimitiveValue::CSS_KHZ;
    
    return 0;
}

void CSSParser::checkForOrphanedUnits()
{
    if (strict || inShorthand())
        return;
        
    // The purpose of this code is to implement the WinIE quirk that allows unit types to be separated from their numeric values
    // by whitespace, so e.g., width: 20 px instead of width:20px.  This is invalid CSS, so we don't do this in strict mode.
    Value* numericVal = 0;
    unsigned size = valueList->size();
    for (unsigned i = 0; i < size; i++) {
        Value* value = valueList->valueAt(i);
        if (numericVal) {
            // Change the unit type of the numeric val to match.
            int unit = unitFromString(value);
            if (unit) {
                numericVal->unit = unit;
                numericVal = 0;

                // Now delete the bogus unit value.
                valueList->deleteValueAt(i);
                i--; // We're safe even though |i| is unsigned, since we only hit this code if we had a previous numeric value (so |i| is always > 0 here).
                size--;
                continue;
            }
        }
        
        numericVal = (value->unit == CSSPrimitiveValue::CSS_NUMBER) ? value : 0;
    }
}

/* Modern flex/grid keywords spelled the way the flexbox module words them do
 * not exist in the generated keyword table, and adding them globally would
 * break properties that reuse the same words (white-space: nowrap,
 * border-collapse: ...). They are translated here, scoped to the property
 * being parsed; the property *names* are aliased onto the -webkit-box
 * vocabulary in CSSGrammar (getPropertyID). */
static int modernKeywordID(int propId, const Value* value)
{
    String word;

    if (!value || value->unit != CSSPrimitiveValue::CSS_IDENT)
        return 0;

    word = domString(value->string).lower();

    switch (propId) {
    case CSS_PROP_DISPLAY:
        if (word == "flex") return CSS_VAL__WEBKIT_BOX;
        if (word == "inline-flex") return CSS_VAL__WEBKIT_INLINE_BOX;
        if (word == "grid") return CSS_VAL_GRID;
        if (word == "inline-grid") return CSS_VAL_INLINE_BLOCK;
        /* display:contents is approximated as a block box; the keyword table
         * has no id for it and an unknown ident otherwise maps to NONE and
         * drops the whole subtree (WB's WideScreen slot relies on it). */
        if (word == "contents") return CSS_VAL_BLOCK;
        break;
    case CSS_PROP__WEBKIT_BOX_ORIENT:   /* flex-direction */
        if (word == "row") return CSS_VAL_HORIZONTAL;
        if (word == "column") return CSS_VAL_VERTICAL;
        break;
    case CSS_PROP__WEBKIT_BOX_PACK:     /* justify-content */
        if (word == "flex-start") return CSS_VAL_START;
        if (word == "flex-end") return CSS_VAL_END;
        if (word == "center") return CSS_VAL_CENTER;
        if (word == "space-between") return CSS_VAL_JUSTIFY;
        if (word == "space-around") return CSS_VAL_JUSTIFY;
        break;
    case CSS_PROP__WEBKIT_BOX_ALIGN:    /* align-items */
        if (word == "flex-start") return CSS_VAL_START;
        if (word == "flex-end") return CSS_VAL_END;
        /* center/baseline/stretch are what every modern layout uses; they
         * were missing, so `align-items:center` was dropped and content stuck
         * to the top (the DeepSeek login button text, for instance). */
        if (word == "center") return CSS_VAL_CENTER;
        if (word == "baseline") return CSS_VAL_BASELINE;
        if (word == "stretch") return CSS_VAL_STRETCH;
        break;
    case CSS_PROP_ALIGN_CONTENT:
        if (word == "flex-start" || word == "start") return CSS_VAL_START;
        if (word == "flex-end" || word == "end") return CSS_VAL_END;
        if (word == "center") return CSS_VAL_CENTER;
        if (word == "space-between" || word == "space-around") return CSS_VAL_JUSTIFY;
        if (word == "stretch") return CSS_VAL_STRETCH;
        break;
    case CSS_PROP__WEBKIT_BOX_LINES:    /* flex-wrap */
        if (word == "wrap") return CSS_VAL_MULTIPLE;
        if (word == "nowrap") return CSS_VAL_SINGLE;
        break;
    case CSS_PROP__WEBKIT_APP_REGION:
        if (word == "drag") return CSS_VAL_ELEMENT;
        if (word == "no-drag") return CSS_VAL_NONE;
        break;
    }

    return 0;
}

/* CSS Box Alignment allows an overflow keyword before the alignment keyword:
 * `align-items: safe center`, `justify-content: unsafe flex-end`. The 2008
 * parser only knows a single keyword per alignment property, so a two-token
 * value used to be rejected wholesale (DeepSeek's footer used
 * `align-items: safe center` and its `center` was lost together with `safe`).
 * Drop the overflow keyword and keep the alignment keyword: `safe` only
 * changes behaviour when the item overflows, which this renderer does not
 * model anyway. */
static void stripAlignmentOverflowKeywords(ValueList* values, int propId)
{
    if (propId != CSS_PROP__WEBKIT_BOX_PACK &&    /* justify-content */
        propId != CSS_PROP__WEBKIT_BOX_ALIGN &&   /* align-items */
        propId != CSS_PROP__WEBKIT_BOX_LINES)     /* flex-wrap (paranoia) */
        return;

    if (!values || values->size() < 2)
        return;

    for (unsigned i = 0; i < values->size(); ) {
        Value* v = values->valueAt(i);

        if (v && v->unit == CSSPrimitiveValue::CSS_IDENT && !v->id) {
            String word = domString(v->string).lower();

            if (word == "safe" || word == "unsafe") {
                values->deleteValueAt(i);
                continue;
            }
        }

        ++i;
    }
}

/* ---- calc() with a percentage term ---------------------------------------
 * foldCalcConstants() cannot turn `calc(100% - 24px)` into a single px value,
 * and the 2008 grammar cannot parse calc() at all: `expr` has no '+'/'-'
 * operators, so the declaration dies in yacc before parseValue() would see a
 * function value. A dimension token, however, is an ordinary term. The text
 * rewriter therefore encodes the two parts in the unit text:
 *
 *     0agbcalcP<pct-milli>X<px-milli>      e.g. 0agbcalcP100000X-24000
 *
 * which means 100% - 24px. Here it becomes a CSS_CALC_LENGTH primitive;
 * CSSStyleSelector turns that into Length(Calculated), and the percentage
 * still resolves against the containing block during layout. */
static bool calcFromDimensionToken(const ParseString& token, double& percent, int& px)
{
    String text = domString(token);

    if (!text.startsWith("0agbcalcP"))
        return false;

    const UChar* chars = text.characters();
    unsigned len = text.length();
    unsigned i = 9;   /* strlen("0agbcalcP") */

    auto readMilli = [&](long& out) -> bool {
        bool negative = false;
        if (i < len && chars[i] == '-') {
            negative = true;
            ++i;
        }
        if (i >= len || chars[i] < '0' || chars[i] > '9')
            return false;
        long value = 0;
        while (i < len && chars[i] >= '0' && chars[i] <= '9') {
            value = value * 10 + (chars[i] - '0');
            if (value > 100000000L)
                return false;
            ++i;
        }
        out = negative ? -value : value;
        return true;
    };

    long pctMilli = 0;
    if (!readMilli(pctMilli))
        return false;
    if (i >= len || chars[i] != 'X')
        return false;
    ++i;

    long pxMilli = 0;
    if (!readMilli(pxMilli) || i != len)
        return false;

    percent = pctMilli / 1000.0;
    px = (int)(pxMilli / 1000);
    return true;
}

/* Properties whose layout code resolves Length(Calculated). Anything else
 * keeps the old behaviour (the declaration is dropped) rather than risking a
 * Length type that a rendering path does not understand. */
static bool propertyAcceptsCalcLength(int propId)
{
    switch (propId) {
    case CSS_PROP_WIDTH:
    case CSS_PROP_HEIGHT:
    case CSS_PROP_MIN_WIDTH:
    case CSS_PROP_MIN_HEIGHT:
    case CSS_PROP_MAX_WIDTH:
    case CSS_PROP_MAX_HEIGHT:
    case CSS_PROP_MARGIN_TOP:
    case CSS_PROP_MARGIN_RIGHT:
    case CSS_PROP_MARGIN_BOTTOM:
    case CSS_PROP_MARGIN_LEFT:
    case CSS_PROP_PADDING_TOP:
    case CSS_PROP_PADDING_RIGHT:
    case CSS_PROP_PADDING_BOTTOM:
    case CSS_PROP_PADDING_LEFT:
    case CSS_PROP_TOP:
    case CSS_PROP_RIGHT:
    case CSS_PROP_BOTTOM:
    case CSS_PROP_LEFT:
    case CSS_PROP_TEXT_INDENT:
    case CSS_PROP_FLEX_BASIS:
        return true;
    default:
        return false;
    }
}

/* CSS-wide keyword `unset`: inherited properties behave as `inherit`, every
 * other property as `initial`. This engine has no per-property inherited flag,
 * so the list covers the properties it implements. Unknown/new properties
 * default to non-inherited, which is the common case in CSS. */
static bool isInheritedProperty(int propId)
{
    switch (propId) {
    case CSS_PROP_BORDER_COLLAPSE:
    case CSS_PROP_BORDER_SPACING:
    case CSS_PROP_CAPTION_SIDE:
    case CSS_PROP_COLOR:
    case CSS_PROP_CURSOR:
    case CSS_PROP_DIRECTION:
    case CSS_PROP_EMPTY_CELLS:
    case CSS_PROP_FONT:
    case CSS_PROP_FONT_FAMILY:
    case CSS_PROP_FONT_SIZE:
    case CSS_PROP_FONT_STRETCH:
    case CSS_PROP_FONT_STYLE:
    case CSS_PROP_FONT_VARIANT:
    case CSS_PROP_FONT_WEIGHT:
    case CSS_PROP_LETTER_SPACING:
    case CSS_PROP_LINE_HEIGHT:
    case CSS_PROP_LIST_STYLE:
    case CSS_PROP_LIST_STYLE_IMAGE:
    case CSS_PROP_LIST_STYLE_POSITION:
    case CSS_PROP_LIST_STYLE_TYPE:
    case CSS_PROP_ORPHANS:
    case CSS_PROP_QUOTES:
    case CSS_PROP_TEXT_ALIGN:
    case CSS_PROP_TEXT_INDENT:
    case CSS_PROP_TEXT_SHADOW:
    case CSS_PROP_TEXT_TRANSFORM:
    case CSS_PROP_VISIBILITY:
    case CSS_PROP_WHITE_SPACE:
    case CSS_PROP_WIDOWS:
    case CSS_PROP_WORD_BREAK:
    case CSS_PROP_WORD_SPACING:
    case CSS_PROP_WORD_WRAP:
    case CSS_PROP__WEBKIT_BORDER_HORIZONTAL_SPACING:
    case CSS_PROP__WEBKIT_BORDER_VERTICAL_SPACING:
    case CSS_PROP__WEBKIT_FONT_SIZE_DELTA:
    case CSS_PROP__WEBKIT_LINE_BREAK:
    case CSS_PROP__WEBKIT_NBSP_MODE:
    case CSS_PROP__WEBKIT_RTL_ORDERING:
    case CSS_PROP__WEBKIT_TEXT_DECORATIONS_IN_EFFECT:
    case CSS_PROP__WEBKIT_TEXT_FILL_COLOR:
    case CSS_PROP__WEBKIT_TEXT_SECURITY:
    case CSS_PROP__WEBKIT_TEXT_SIZE_ADJUST:
    case CSS_PROP__WEBKIT_TEXT_STROKE_COLOR:
    case CSS_PROP__WEBKIT_TEXT_STROKE_WIDTH:
    case CSS_PROP__WEBKIT_USER_MODIFY:
        return true;
    default:
        return false;
    }
}

bool CSSParser::parseValue(int propId, bool important)
{
    if (!valueList)
        return false;

    /* Grid track templates: preserve the authored text (fr / repeat / minmax
     * are interpreted by RenderGrid). The value grammar accepts the tokens and
     * valueText() re-serialises them with spaces and commas intact. */
    if (propId == CSS_PROP_GRID_TEMPLATE_COLUMNS || propId == CSS_PROP_GRID_TEMPLATE_ROWS
        || propId == CSS_PROP_GRID_AUTO_ROWS || propId == CSS_PROP_GRID_AUTO_COLUMNS
        || propId == CSS_PROP_GRID_COLUMN || propId == CSS_PROP_GRID_ROW
        || propId == CSS_PROP_GRID_TEMPLATE_AREAS || propId == CSS_PROP_GRID_AREA) {
        String raw = valueText(valueList);
        if (raw.isEmpty())
            return false;
        addProperty(propId, new CSSPrimitiveValue(raw, CSSPrimitiveValue::CSS_STRING), important);
        return true;
    }

    stripAlignmentOverflowKeywords(valueList, propId);

    /* A bare rem length cannot be resolved here (a stylesheet parse has no
     * root font size): keep the whole declaration raw and let the element
     * pass fold it. Without this the grammar rejects the CSS_DIMENSION token
     * and the property silently disappears. */
    if (m_valueRootFontPx <= 0 && valueListHasRemLength(valueList)) {
        addRawValueProperty(propId, valueText(valueList), String(), important);
        return true;
    }

    Value *value = valueList->current();

    if (!value)
        return false;

    /* quotes: [ <string> <string> ]+ | none | auto | inherit. The ident forms
     * fall into the generic "any ident is fine" group far below, but the
     * string list has to become a value list here or the whole declaration is
     * dropped (`quotes: '"' '"'` is legal CSS 2.1 and css3test's probe uses
     * it). */
    if (propId == CSS_PROP_QUOTES && value->unit == CSSPrimitiveValue::CSS_STRING)
        return parseQuotes(propId, important);

    /* A calc() with font-relative units was hex-encoded into an identifier by
     * foldCalcConstants (a stylesheet parse has no font size). Turn it back
     * into a raw `calc(...)` declaration; CSSStyleSelector re-parses it per
     * element, where the font is known, and folds it there (hist-lessons R88). */
    if (value->unit == CSSPrimitiveValue::CSS_IDENT) {
        String placeholder = domString(value->string);

        if (placeholder.startsWith("agbfontcalcx")) {
            std::vector<UChar> decoded;
            bool ok = true;

            for (unsigned k = 12; k + 1 < placeholder.length(); k += 2) {
                int high = placeholder[k] <= '9' ? placeholder[k] - '0' : placeholder[k] - 'a' + 10;
                int low = placeholder[k + 1] <= '9' ? placeholder[k + 1] - '0' : placeholder[k + 1] - 'a' + 10;

                if (high < 0 || high > 15 || low < 0 || low > 15) {
                    ok = false;
                    break;
                }
                decoded.push_back((UChar)((high << 4) | low));
            }

            if (ok && !decoded.empty()) {
                String expression(&decoded[0], (unsigned)decoded.size());

                addRawValueProperty(propId, String("calc(") + expression + String(")"), String(), important);
                return true;
            }
        }
    }
    int id = value->id;

    /* flex / grid spellings translated to the box vocabulary this engine
     * renders (see modernKeywordID). */
    if (!id) {
        int modern = modernKeywordID(propId, value);

        if (modern)
            id = modern;
    }

    /* calc() mixing a percentage with a length arrives as an encoded dimension
     * token (see calcFromDimensionToken); the per-property branches below only
     * accept plain lengths/percentages, so handle it here. */
    if (!id && value->unit == CSSPrimitiveValue::CSS_DIMENSION
        && propertyAcceptsCalcLength(propId)) {
        double percent = 0;
        int px = 0;

        if (calcFromDimensionToken(value->string, percent, px)) {
            valueList->next();
            addProperty(propId, new CSSPrimitiveValue(percent, px), important);
            return true;
        }
    }

    int num = inShorthand() ? 1 : valueList->size();

    if (id == CSS_VAL_INHERIT) {
        if (num != 1)
            return false;
        addProperty(propId, new CSSInheritedValue(), important);
        return true;
    }
    else if (id == CSS_VAL_INITIAL) {
        if (num != 1)
            return false;
        addProperty(propId, new CSSInitialValue(false), important);
        return true;
    }
    else if (!id && value->unit == CSSPrimitiveValue::CSS_IDENT
             && equalIgnoringCase(domString(value->string), "unset")) {
        /* `unset` is not in the generated keyword table; recognise it by text
         * so pages that use the CSS-wide keyword (Baidu's guide bubble sets
         * `img { width: unset }`) do not lose the declaration and fall back to
         * a lower-specificity width. */
        if (num != 1)
            return false;

        if (isInheritedProperty(propId))
            addProperty(propId, new CSSInheritedValue(), important);
        else
            addProperty(propId, new CSSInitialValue(false), important);
        return true;
    }

    bool valid_primitive = false;
    CSSValue *parsedValue = 0;

    // In quirks mode, we will look for units that have been incorrectly separated from the number they belong to
    // by a space.  We go ahead and associate the unit with the number even though it is invalid CSS.
    checkForOrphanedUnits();

    switch (static_cast<CSSPropertyID>(propId)) {
        /* The comment to the left defines all valid value of this properties as defined
         * in CSS 2, Appendix F. Property index
         */

        /* All the CSS properties are not supported by the renderer at the moment.
         * Note that all the CSS2 Aural properties are only checked, if CSS_AURAL is defined
         * (see parseAuralValues). As we don't support them at all this seems reasonable.
         */

    case CSS_PROP_SIZE:                 // <length>{1,2} | auto | portrait | landscape | inherit
    case CSS_PROP_QUOTES:               // [<string> <string>]+ | none | inherit
        if (id)
            valid_primitive = true;
        break;
    case CSS_PROP_UNICODE_BIDI:         // normal | embed | bidi-override | inherit
        if (id == CSS_VAL_NORMAL ||
             id == CSS_VAL_EMBED ||
             id == CSS_VAL_BIDI_OVERRIDE)
            valid_primitive = true;
        break;

    case CSS_PROP_POSITION:             // static | relative | absolute | fixed | sticky | inherit
        if (id == CSS_VAL_STATIC ||
             id == CSS_VAL_RELATIVE ||
             id == CSS_VAL_ABSOLUTE ||
             id == CSS_VAL_FIXED)
            valid_primitive = true;
        else if (!id && value->unit == CSSPrimitiveValue::CSS_IDENT) {
            /* `sticky` is not in CSSValueKeywords.in and regenerating the gperf
             * table would renumber every keyword id. Carry the word through as
             * a string and let CSSStyleSelector map it (same trick as `unset`). */
            String word = domString(value->string).lower();
            if (word == "sticky" || word == "-webkit-sticky") {
                valueList->next();
                addProperty(propId, new CSSPrimitiveValue(String("sticky"),
                                                          CSSPrimitiveValue::CSS_STRING), important);
                return true;
            }
        }
        break;

    case CSS_PROP_PAGE_BREAK_AFTER:     // auto | always | avoid | left | right | inherit
    case CSS_PROP_PAGE_BREAK_BEFORE:
    case CSS_PROP__WEBKIT_COLUMN_BREAK_AFTER:
    case CSS_PROP__WEBKIT_COLUMN_BREAK_BEFORE:
        if (id == CSS_VAL_AUTO ||
             id == CSS_VAL_ALWAYS ||
             id == CSS_VAL_AVOID ||
             id == CSS_VAL_LEFT ||
             id == CSS_VAL_RIGHT)
            valid_primitive = true;
        break;

    case CSS_PROP_PAGE_BREAK_INSIDE:    // avoid | auto | inherit
    case CSS_PROP__WEBKIT_COLUMN_BREAK_INSIDE:
        if (id == CSS_VAL_AUTO || id == CSS_VAL_AVOID)
            valid_primitive = true;
        break;

    case CSS_PROP_EMPTY_CELLS:          // show | hide | inherit
        if (id == CSS_VAL_SHOW ||
             id == CSS_VAL_HIDE)
            valid_primitive = true;
        break;

    case CSS_PROP_CONTENT:              // [ <string> | <uri> | <counter> | attr(X) | open-quote |
        // close-quote | no-open-quote | no-close-quote ]+ | inherit
        return parseContent(propId, important);
        break;

    case CSS_PROP_WHITE_SPACE:          // normal | pre | nowrap | inherit
        if (id == CSS_VAL_NORMAL ||
            id == CSS_VAL_PRE ||
            id == CSS_VAL_PRE_WRAP ||
            id == CSS_VAL_PRE_LINE ||
            id == CSS_VAL_NOWRAP)
            valid_primitive = true;
        break;

    case CSS_PROP_CLIP:                 // <shape> | auto | inherit
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else if (value->unit == Value::QFunction)
            return parseShape(propId, important);
        break;

    /* Start of supported CSS properties with validation. This is needed for parseShorthand to work
     * correctly and allows optimization in WebCore::applyRule(..)
     */
    case CSS_PROP_CAPTION_SIDE:         // top | bottom | left | right | inherit
        if (id == CSS_VAL_LEFT || id == CSS_VAL_RIGHT ||
            id == CSS_VAL_TOP || id == CSS_VAL_BOTTOM)
            valid_primitive = true;
        break;

    case CSS_PROP_BORDER_COLLAPSE:      // collapse | separate | inherit
        if (id == CSS_VAL_COLLAPSE || id == CSS_VAL_SEPARATE)
            valid_primitive = true;
        break;

    case CSS_PROP_VISIBILITY:           // visible | hidden | collapse | inherit
        if (id == CSS_VAL_VISIBLE || id == CSS_VAL_HIDDEN || id == CSS_VAL_COLLAPSE)
            valid_primitive = true;
        break;

    case CSS_PROP_OVERFLOW: {
        ShorthandScope scope(this, propId);
        if (num != 1 || !parseValue(CSS_PROP_OVERFLOW_X, important))
            return false;
        CSSValue* value = parsedProperties[numParsedProperties - 1]->value();
        addProperty(CSS_PROP_OVERFLOW_Y, value, important);
        return true;
    }
    case CSS_PROP_OVERFLOW_X:
    case CSS_PROP_OVERFLOW_Y:           // visible | hidden | scroll | auto | marquee | overlay | inherit
        if (id == CSS_VAL_VISIBLE || id == CSS_VAL_HIDDEN || id == CSS_VAL_SCROLL || id == CSS_VAL_AUTO ||
            id == CSS_VAL_OVERLAY || id == CSS_VAL__WEBKIT_MARQUEE)
            valid_primitive = true;
        break;

    case CSS_PROP_LIST_STYLE_POSITION:  // inside | outside | inherit
        if (id == CSS_VAL_INSIDE || id == CSS_VAL_OUTSIDE)
            valid_primitive = true;
        break;

    case CSS_PROP_LIST_STYLE_TYPE:
        // disc | circle | square | decimal | decimal-leading-zero | lower-roman |
        // upper-roman | lower-greek | lower-alpha | lower-latin | upper-alpha |
        // upper-latin | hebrew | armenian | georgian | cjk-ideographic | hiragana |
        // katakana | hiragana-iroha | katakana-iroha | none | inherit
        if ((id >= CSS_VAL_DISC && id <= CSS_VAL_KATAKANA_IROHA) || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;

    case CSS_PROP_DISPLAY:
        // inline | block | list-item | run-in | inline-block | table |
        // inline-table | table-row-group | table-header-group | table-footer-group | table-row |
        // table-column-group | table-column | table-cell | table-caption | box | inline-box | none | inherit
        if ((id >= CSS_VAL_INLINE && id <= CSS_VAL__WEBKIT_INLINE_BOX) || id == CSS_VAL_NONE || id == CSS_VAL_GRID)
            valid_primitive = true;
        break;

    case CSS_PROP_DIRECTION:            // ltr | rtl | inherit
        if (id == CSS_VAL_LTR || id == CSS_VAL_RTL)
            valid_primitive = true;
        break;

    case CSS_PROP_TEXT_TRANSFORM:       // capitalize | uppercase | lowercase | none | inherit
        if ((id >= CSS_VAL_CAPITALIZE && id <= CSS_VAL_LOWERCASE) || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;

    case CSS_PROP_FLOAT:                // left | right | none | inherit + center for buggy CSS
        if (id == CSS_VAL_LEFT || id == CSS_VAL_RIGHT ||
             id == CSS_VAL_NONE || id == CSS_VAL_CENTER)
            valid_primitive = true;
        break;

    case CSS_PROP_CLEAR:                // none | left | right | both | inherit
        if (id == CSS_VAL_NONE || id == CSS_VAL_LEFT ||
             id == CSS_VAL_RIGHT|| id == CSS_VAL_BOTH)
            valid_primitive = true;
        break;

    case CSS_PROP_TEXT_ALIGN:
        // left | right | center | justify | webkit_left | webkit_right | webkit_center | start | end | <string> | inherit
        if ((id >= CSS_VAL__WEBKIT_AUTO && id <= CSS_VAL__WEBKIT_CENTER) || id == CSS_VAL_START || id == CSS_VAL_END ||
             value->unit == CSSPrimitiveValue::CSS_STRING)
            valid_primitive = true;
        break;

    case CSS_PROP_OUTLINE_STYLE:        // <border-style> | auto | inherit
        if (id == CSS_VAL_AUTO) {
            valid_primitive = true;
            break;
        } // Fall through!
    case CSS_PROP_BORDER_TOP_STYLE:     //// <border-style> | inherit
    case CSS_PROP_BORDER_RIGHT_STYLE:   //   Defined as:    none | hidden | dotted | dashed |
    case CSS_PROP_BORDER_BOTTOM_STYLE:  //   solid | double | groove | ridge | inset | outset
    case CSS_PROP_BORDER_LEFT_STYLE:
    case CSS_PROP__WEBKIT_COLUMN_RULE_STYLE:
        if (id >= CSS_VAL_NONE && id <= CSS_VAL_DOUBLE)
            valid_primitive = true;
        break;

    case CSS_PROP_FONT_WEIGHT:  // normal | bold | bolder | lighter | 100 | 200 | 300 | 400 |
        // 500 | 600 | 700 | 800 | 900 | inherit
        if (id >= CSS_VAL_NORMAL && id <= CSS_VAL_900) {
            // Allready correct id
            valid_primitive = true;
        } else if (validUnit(value, FInteger|FNonNeg, false)) {
            int weight = (int)value->fValue;
            if ((weight % 100))
                break;
            weight /= 100;
            if (weight >= 1 && weight <= 9) {
                id = CSS_VAL_100 + weight - 1;
                valid_primitive = true;
            }
        }
        break;

    case CSS_PROP_BORDER_SPACING: {
        const int properties[2] = { CSS_PROP__WEBKIT_BORDER_HORIZONTAL_SPACING,
                                    CSS_PROP__WEBKIT_BORDER_VERTICAL_SPACING };
        if (num == 1) {
            ShorthandScope scope(this, CSS_PROP_BORDER_SPACING);
            if (!parseValue(properties[0], important))
                return false;
            CSSValue* value = parsedProperties[numParsedProperties-1]->value();
            addProperty(properties[1], value, important);
            return true;
        }
        else if (num == 2) {
            ShorthandScope scope(this, CSS_PROP_BORDER_SPACING);
            if (!parseValue(properties[0], important) || !parseValue(properties[1], important))
                return false;
            return true;
        }
        return false;
    }
    case CSS_PROP__WEBKIT_BORDER_HORIZONTAL_SPACING:
    case CSS_PROP__WEBKIT_BORDER_VERTICAL_SPACING:
        valid_primitive = validUnit(value, FLength|FNonNeg, strict);
        break;
    case CSS_PROP_SCROLLBAR_FACE_COLOR:         // IE5.5
    case CSS_PROP_SCROLLBAR_SHADOW_COLOR:       // IE5.5
    case CSS_PROP_SCROLLBAR_HIGHLIGHT_COLOR:    // IE5.5
    case CSS_PROP_SCROLLBAR_3DLIGHT_COLOR:      // IE5.5
    case CSS_PROP_SCROLLBAR_DARKSHADOW_COLOR:   // IE5.5
    case CSS_PROP_SCROLLBAR_TRACK_COLOR:        // IE5.5
    case CSS_PROP_SCROLLBAR_ARROW_COLOR:        // IE5.5
        if (strict)
            break;
        /* nobreak */
    case CSS_PROP_OUTLINE_COLOR:        // <color> | invert | inherit
        // Outline color has "invert" as additional keyword.
        // Also, we want to allow the special focus color even in strict parsing mode.
        if (propId == CSS_PROP_OUTLINE_COLOR && (id == CSS_VAL_INVERT || id == CSS_VAL__WEBKIT_FOCUS_RING_COLOR)) {
            valid_primitive = true;
            break;
        }
        /* nobreak */
    case CSS_PROP_BACKGROUND_COLOR:     // <color> | inherit
    case CSS_PROP_BORDER_TOP_COLOR:     // <color> | inherit
    case CSS_PROP_BORDER_RIGHT_COLOR:   // <color> | inherit
    case CSS_PROP_BORDER_BOTTOM_COLOR:  // <color> | inherit
    case CSS_PROP_BORDER_LEFT_COLOR:    // <color> | inherit
    case CSS_PROP_COLOR:                // <color> | inherit
    case CSS_PROP_TEXT_LINE_THROUGH_COLOR: // CSS3 text decoration colors
    case CSS_PROP_TEXT_UNDERLINE_COLOR:
    case CSS_PROP_TEXT_OVERLINE_COLOR:
    case CSS_PROP__WEBKIT_COLUMN_RULE_COLOR:
    case CSS_PROP__WEBKIT_TEXT_FILL_COLOR:
    case CSS_PROP__WEBKIT_TEXT_STROKE_COLOR:
        if (id == CSS_VAL__WEBKIT_TEXT)
            valid_primitive = true; // Always allow this, even when strict parsing is on,
                                    // since we use this in our UA sheets.
        else if (id >= CSS_VAL_AQUA && id <= CSS_VAL_WINDOWTEXT || id == CSS_VAL_MENU ||
             (id >= CSS_VAL__WEBKIT_FOCUS_RING_COLOR && id < CSS_VAL__WEBKIT_TEXT && !strict)) {
            valid_primitive = true;
        } else {
            parsedValue = parseColor();
            if (parsedValue)
                valueList->next();
        }
        break;

    case CSS_PROP_CURSOR: {
        // [<uri>,]*  [ auto | crosshair | default | pointer | progress | move | e-resize | ne-resize |
        // nw-resize | n-resize | se-resize | sw-resize | s-resize | w-resize | ew-resize | 
        // ns-resize | nesw-resize | nwse-resize | col-resize | row-resize | text | wait | help ] ] | inherit
        CSSValueList* list = 0;
        while (value && value->unit == CSSPrimitiveValue::CSS_URI) {
            if (!list)
                list = new CSSValueList; 
            String uri = parseURL(domString(value->string));
            Vector<int> coords;
            value = valueList->next();
            while (value && value->unit == CSSPrimitiveValue::CSS_NUMBER) {
                coords.append(int(value->fValue));
                value = valueList->next();
            }
            IntPoint hotspot;
            int nrcoords = coords.size();
            if (nrcoords > 0 && nrcoords != 2) {
                if (strict) { // only support hotspot pairs in strict mode
                    delete list;
                    return false;
                }
            } else if(strict && nrcoords == 2)
                hotspot = IntPoint(coords[0], coords[1]);
            if (strict || coords.size() == 0) {
#if ENABLE(SVG)
                if (uri.startsWith("#"))
                    list->append(new CSSPrimitiveValue(uri, CSSPrimitiveValue::CSS_URI));
                else
#endif
                if (!uri.isEmpty()) {
                    list->append(new CSSCursorImageValue(
                                 String(KURL(styleElement->baseURL().deprecatedString(), uri.deprecatedString()).url()),
                                 hotspot, styleElement));
                }
            }
            if ((strict && !value) || (value && !(value->unit == Value::Operator && value->iValue == ','))) {
                delete list;
                return false;
            }
            value = valueList->next(); // comma
        }
        if (list) {
            if (!value) { // no value after url list (MSIE 5 compatibility)
                if (list->length() != 1) {
                    delete list;
                    return false;
                }
            } else if (!strict && value->id == CSS_VAL_HAND) // MSIE 5 compatibility :/
                list->append(new CSSPrimitiveValue(CSS_VAL_POINTER));
            else if (value && ((value->id >= CSS_VAL_AUTO && value->id <= CSS_VAL_ALL_SCROLL) || value->id == CSS_VAL_COPY || value->id == CSS_VAL_NONE))
                list->append(new CSSPrimitiveValue(value->id));
            valueList->next();
            parsedValue = list;
            break;
        }
        id = value->id;
        if (!strict && value->id == CSS_VAL_HAND) { // MSIE 5 compatibility :/
            id = CSS_VAL_POINTER;
            valid_primitive = true;
        } else if ((value->id >= CSS_VAL_AUTO && value->id <= CSS_VAL_ALL_SCROLL) || value->id == CSS_VAL_COPY || value->id == CSS_VAL_NONE)
            valid_primitive = true;
        break;
    }

    case CSS_PROP_BACKGROUND_ATTACHMENT:
    case CSS_PROP__WEBKIT_BACKGROUND_CLIP:
    case CSS_PROP__WEBKIT_BACKGROUND_COMPOSITE:
    case CSS_PROP_BACKGROUND_IMAGE:
    case CSS_PROP__WEBKIT_BACKGROUND_ORIGIN:
    case CSS_PROP_BACKGROUND_POSITION:
    case CSS_PROP_BACKGROUND_POSITION_X:
    case CSS_PROP_BACKGROUND_POSITION_Y:
    case CSS_PROP__WEBKIT_BACKGROUND_SIZE:
    case CSS_PROP_BACKGROUND_REPEAT: {
        CSSValue *val1 = 0, *val2 = 0;
        int propId1, propId2;
        bool rejectSvg = (propId == CSS_PROP_BACKGROUND_IMAGE);
        if (rejectSvg)
            m_rejectSvgBackground = true;
        bool parsed = parseBackgroundProperty(propId, propId1, propId2, val1, val2);
        m_rejectSvgBackground = false;
        if (parsed) {
            addProperty(propId1, val1, important);
            if (val2)
                addProperty(propId2, val2, important);
            return true;
        }
        return false;
    }
    case CSS_PROP_LIST_STYLE_IMAGE:     // <uri> | none | inherit
        if (id == CSS_VAL_NONE) {
            parsedValue = new CSSImageValue();
            valueList->next();
        }
        else if (value->unit == CSSPrimitiveValue::CSS_URI) {
            // ### allow string in non strict mode?
            String uri = parseURL(domString(value->string));
            if (!uri.isEmpty()) {
                parsedValue = new CSSImageValue(
                    String(KURL(styleElement->baseURL().deprecatedString(), uri.deprecatedString()).url()),
                    styleElement);
                valueList->next();
            }
        }
        break;

    case CSS_PROP__WEBKIT_TEXT_STROKE_WIDTH:
    case CSS_PROP_OUTLINE_WIDTH:        // <border-width> | inherit
    case CSS_PROP_BORDER_TOP_WIDTH:     //// <border-width> | inherit
    case CSS_PROP_BORDER_RIGHT_WIDTH:   //   Which is defined as
    case CSS_PROP_BORDER_BOTTOM_WIDTH:  //   thin | medium | thick | <length>
    case CSS_PROP_BORDER_LEFT_WIDTH:
    case CSS_PROP__WEBKIT_COLUMN_RULE_WIDTH:
        if (id == CSS_VAL_THIN || id == CSS_VAL_MEDIUM || id == CSS_VAL_THICK)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FLength, strict);
        break;

    case CSS_PROP_LETTER_SPACING:       // normal | <length> | inherit
    case CSS_PROP_WORD_SPACING:         // normal | <length> | inherit
        if (id == CSS_VAL_NORMAL)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FLength, strict);
        break;

    case CSS_PROP_ROW_GAP:              // normal | <length> | <percentage>
    case CSS_PROP_COLUMN_GAP:
        if (id == CSS_VAL_NORMAL)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FLength | FPercent | FNonNeg, strict);
        break;

    case CSS_PROP_ASPECT_RATIO:         // auto | <number> [ / <number> ]?
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else if (value->unit == CSSPrimitiveValue::CSS_NUMBER) {
            valid_primitive = value->fValue > 0;
            /* '16 / 9' and '16/9': consume the denominator and fold it into the
             * ratio (the renderer only needs width/height). */
            if (valid_primitive) {
                Value* next = valueList->next();

                if (next) {
                    if (next->unit != Value::Operator || next->iValue != '/') {
                        valid_primitive = false;
                    } else {
                        Value* denominator = valueList->next();

                        if (!denominator || denominator->unit != CSSPrimitiveValue::CSS_NUMBER ||
                            denominator->fValue <= 0)
                            valid_primitive = false;
                        else
                            value->fValue = value->fValue / denominator->fValue;
                    }
                }
            }
        }
        break;

    case CSS_PROP_FLEX:                 // <grow> <shrink>? || <basis>
        return parseFlexShorthand(important);

    case CSS_PROP_FLEX_SHRINK:          // <number>
        valid_primitive = validUnit(value, FNumber | FNonNeg, strict);
        break;

    case CSS_PROP_FLEX_BASIS:           // <length> | <percentage> | auto
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else
            valid_primitive = !id && validUnit(value, FLength | FPercent | FNonNeg, strict);
        break;

    case CSS_PROP_SCROLLBAR_WIDTH:      // auto | thin | none
        if (id == CSS_VAL_AUTO || id == CSS_VAL_THIN || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;

    case CSS_PROP_ALIGN_CONTENT:        // flex-start | center | flex-end | space-between | stretch
        if (id == CSS_VAL_START || id == CSS_VAL_END || id == CSS_VAL_CENTER ||
            id == CSS_VAL_JUSTIFY || id == CSS_VAL_STRETCH)
            valid_primitive = true;
        break;

    case CSS_PROP_WORD_BREAK:          // normal | break-all | break-word (this is a custom extension)
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_BREAK_ALL || id == CSS_VAL_BREAK_WORD)
            valid_primitive = true;
        break;

    case CSS_PROP_WORD_WRAP:           // normal | break-word
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_BREAK_WORD)
            valid_primitive = true;
        break;

    case CSS_PROP_TEXT_INDENT:          // <length> | <percentage> | inherit
    case CSS_PROP_PADDING_TOP:          //// <padding-width> | inherit
    case CSS_PROP_PADDING_RIGHT:        //   Which is defined as
    case CSS_PROP_PADDING_BOTTOM:       //   <length> | <percentage>
    case CSS_PROP_PADDING_LEFT:         ////
    case CSS_PROP__WEBKIT_PADDING_START:
        valid_primitive = (!id && validUnit(value, FLength|FPercent, strict));
        break;

    case CSS_PROP_MAX_HEIGHT:           // <length> | <percentage> | none | inherit
    case CSS_PROP_MAX_WIDTH:            // <length> | <percentage> | none | inherit
        if (id == CSS_VAL_NONE || id == CSS_VAL_INTRINSIC || id == CSS_VAL_MIN_INTRINSIC) {
            valid_primitive = true;
            break;
        }
        /* nobreak */
    case CSS_PROP_MIN_HEIGHT:           // <length> | <percentage> | inherit
    case CSS_PROP_MIN_WIDTH:            // <length> | <percentage> | inherit
        if (id == CSS_VAL_INTRINSIC || id == CSS_VAL_MIN_INTRINSIC)
            valid_primitive = true;
        else
            valid_primitive = (!id && validUnit(value, FLength|FPercent|FNonNeg, strict));
        break;

    case CSS_PROP_FONT_SIZE:
        // <absolute-size> | <relative-size> | <length> | <percentage> | inherit
        if (id >= CSS_VAL_XX_SMALL && id <= CSS_VAL_LARGER)
            valid_primitive = true;
        else
            valid_primitive = (validUnit(value, FLength|FPercent, strict));
        break;

    case CSS_PROP_FONT_STYLE:           // normal | italic | oblique | inherit
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_ITALIC || id == CSS_VAL_OBLIQUE)
            valid_primitive = true;
        break;

    case CSS_PROP_FONT_VARIANT:         // normal | small-caps | inherit
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_SMALL_CAPS)
            valid_primitive = true;
        break;

    case CSS_PROP_VERTICAL_ALIGN:
        // baseline | sub | super | top | text-top | middle | bottom | text-bottom |
        // <percentage> | <length> | inherit

        if (id >= CSS_VAL_BASELINE && id <= CSS_VAL__WEBKIT_BASELINE_MIDDLE)
            valid_primitive = true;
        else
            valid_primitive = (!id && validUnit(value, FLength|FPercent, strict));
        break;

    case CSS_PROP_HEIGHT:               // <length> | <percentage> | auto | inherit
    case CSS_PROP_WIDTH:                // <length> | <percentage> | auto | inherit
        if (id == CSS_VAL_AUTO || id == CSS_VAL_INTRINSIC || id == CSS_VAL_MIN_INTRINSIC)
            valid_primitive = true;
        else
            // ### handle multilength case where we allow relative units
            valid_primitive = (!id && validUnit(value, FLength|FPercent|FNonNeg, strict));
        break;

    case CSS_PROP_BOTTOM:               // <length> | <percentage> | auto | inherit
    case CSS_PROP_LEFT:                 // <length> | <percentage> | auto | inherit
    case CSS_PROP_RIGHT:                // <length> | <percentage> | auto | inherit
    case CSS_PROP_TOP:                  // <length> | <percentage> | auto | inherit
    case CSS_PROP_MARGIN_TOP:           //// <margin-width> | inherit
    case CSS_PROP_MARGIN_RIGHT:         //   Which is defined as
    case CSS_PROP_MARGIN_BOTTOM:        //   <length> | <percentage> | auto | inherit
    case CSS_PROP_MARGIN_LEFT:          ////
    case CSS_PROP__WEBKIT_MARGIN_START:
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else
            valid_primitive = (!id && validUnit(value, FLength|FPercent, strict));
        break;

    case CSS_PROP_Z_INDEX:              // auto | <integer> | inherit
        if (id == CSS_VAL_AUTO) {
            valid_primitive = true;
            break;
        }
        /* nobreak */
    case CSS_PROP_ORPHANS:              // <integer> | inherit
    case CSS_PROP_WIDOWS:               // <integer> | inherit
        // ### not supported later on
        valid_primitive = (!id && validUnit(value, FInteger, false));
        break;

    case CSS_PROP_LINE_HEIGHT:          // normal | <number> | <length> | <percentage> | inherit
        if (id == CSS_VAL_NORMAL)
            valid_primitive = true;
        else
            valid_primitive = (!id && validUnit(value, FNumber|FLength|FPercent, strict));
        break;
    case CSS_PROP_COUNTER_INCREMENT:    // [ <identifier> <integer>? ]+ | none | inherit
        if (id != CSS_VAL_NONE)
            return parseCounter(propId, 1, important);
        valid_primitive = true;
        break;
     case CSS_PROP_COUNTER_RESET:        // [ <identifier> <integer>? ]+ | none | inherit
        if (id != CSS_VAL_NONE)
            return parseCounter(propId, 0, important);
        valid_primitive = true;
        break;
    case CSS_PROP_FONT_FAMILY:
        // [[ <family-name> | <generic-family> ],]* [<family-name> | <generic-family>] | inherit
    {
        parsedValue = parseFontFamily();
        break;
    }

    case CSS_PROP_TEXT_DECORATION:
    case CSS_PROP__WEBKIT_TEXT_DECORATIONS_IN_EFFECT:
        // none | [ underline || overline || line-through || blink ] | inherit
        if (id == CSS_VAL_NONE) {
            valid_primitive = true;
        } else {
            CSSValueList *list = new CSSValueList;
            bool is_valid = true;
            while(is_valid && value) {
                switch (value->id) {
                case CSS_VAL_BLINK:
                    /* Parsed and kept (CSS 2.1 accepts it, Chrome reports it
                     * as supported) even though nothing blinks. Dropping it
                     * left the list empty, so `text-decoration: blink` was
                     * silently discarded. */
                    list->append(new CSSPrimitiveValue(value->id));
                    break;
                case CSS_VAL_UNDERLINE:
                case CSS_VAL_OVERLINE:
                case CSS_VAL_LINE_THROUGH:
                    list->append(new CSSPrimitiveValue(value->id));
                    break;
                default:
                    is_valid = false;
                }
                value = valueList->next();
            }
            if(list->length() && is_valid) {
                parsedValue = list;
                valueList->next();
            } else
                delete list;
        }
        break;

    case CSS_PROP_TABLE_LAYOUT:         // auto | fixed | inherit
        if (id == CSS_VAL_AUTO || id == CSS_VAL_FIXED)
            valid_primitive = true;
        break;

    case CSS_PROP_SRC:  // Only used within @font-face, so cannot use inherit | initial or be !important.  This is a list of urls or local references.
        return parseFontFaceSrc();

    /* CSS3 properties */
    case CSS_PROP__WEBKIT_APPEARANCE:
        if ((id >= CSS_VAL_CHECKBOX && id <= CSS_VAL_TEXTAREA) || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;

    case CSS_PROP__WEBKIT_BINDING:
#if ENABLE(XBL)
        if (id == CSS_VAL_NONE)
            valid_primitive = true;
        else {
            CSSValueList* values = new CSSValueList();
            Value* val;
            CSSValue* parsedValue = 0;
            while ((val = valueList->current())) {
                if (val->unit == CSSPrimitiveValue::CSS_URI) {
                    String value = parseURL(domString(val->string));
                    parsedValue = new CSSPrimitiveValue(
                                    String(KURL(styleElement->baseURL().deprecatedString(), value.deprecatedString()).url()), 
                                    CSSPrimitiveValue::CSS_URI);
                } 
                
                if (parsedValue)
                    values->append(parsedValue);
                else
                    break;
                valueList->next();
            }
            if (values->length()) {
                addProperty(propId, values, important);
                valueList->next();
                return true;
            }
            delete values;
            return false;
        }
#endif
        break;
    case CSS_PROP__WEBKIT_BORDER_IMAGE:
        if (id == CSS_VAL_NONE)
            valid_primitive = true;
        else
            return parseBorderImage(propId, important);
        break;
    case CSS_PROP__WEBKIT_BORDER_TOP_RIGHT_RADIUS:
    case CSS_PROP__WEBKIT_BORDER_TOP_LEFT_RADIUS:
    case CSS_PROP__WEBKIT_BORDER_BOTTOM_LEFT_RADIUS:
    case CSS_PROP__WEBKIT_BORDER_BOTTOM_RIGHT_RADIUS: {
        if (num != 1 && num != 2)
            return false;
        valid_primitive = validUnit(value, FLength, strict);
        if (!valid_primitive)
            return false;
        CSSPrimitiveValue* parsedValue1 = new CSSPrimitiveValue(value->fValue,
                                                                        (CSSPrimitiveValue::UnitTypes)value->unit);
        CSSPrimitiveValue* parsedValue2 = parsedValue1;
        if (num == 2) {
            value = valueList->next();
            valid_primitive = validUnit(value, FLength, strict);
            if (!valid_primitive) {
                delete parsedValue1;
                return false;
            }
            parsedValue2 = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes)value->unit);
        }
        
        Pair* pair = new Pair(parsedValue1, parsedValue2);
        addProperty(propId, new CSSPrimitiveValue(pair), important);
        return true;
    }
    case CSS_PROP__WEBKIT_BORDER_RADIUS:
        return parseBorderRadiusShorthand(important);
    case CSS_PROP_OUTLINE_OFFSET:
        valid_primitive = validUnit(value, FLength, strict);
        break;
    case CSS_PROP_TEXT_SHADOW: // CSS2 property, dropped in CSS2.1, back in CSS3, so treat as CSS3
    case CSS_PROP__WEBKIT_BOX_SHADOW:
        if (id == CSS_VAL_NONE)
            valid_primitive = true;
        else
            return parseShadow(propId, important);
        break;
    case CSS_PROP_OPACITY:
        valid_primitive = validUnit(value, FNumber, strict);
        break;
    case CSS_PROP_ZOOM:
        // Non-standard (IE) property: normal | <number> | <percentage>.
        // Without this case it falls into the SVG parser's default branch and
        // trips its "unimplemented propertyID" assert (style.zoom from script).
        if (id == CSS_VAL_NORMAL)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FNumber | FPercent, false);
        break;
    case CSS_PROP__WEBKIT_BOX_ALIGN:
        if (id == CSS_VAL_STRETCH || id == CSS_VAL_START || id == CSS_VAL_END ||
            id == CSS_VAL_CENTER || id == CSS_VAL_BASELINE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_BOX_DIRECTION:
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_REVERSE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_BOX_LINES:
        if (id == CSS_VAL_SINGLE || id == CSS_VAL_MULTIPLE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_BOX_ORIENT:
        if (id == CSS_VAL_HORIZONTAL || id == CSS_VAL_VERTICAL ||
            id == CSS_VAL_INLINE_AXIS || id == CSS_VAL_BLOCK_AXIS)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_BOX_PACK:
        if (id == CSS_VAL_START || id == CSS_VAL_END ||
            id == CSS_VAL_CENTER || id == CSS_VAL_JUSTIFY)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_BOX_FLEX:
        valid_primitive = validUnit(value, FNumber, strict);
        break;
    case CSS_PROP__WEBKIT_BOX_FLEX_GROUP:
    case CSS_PROP__WEBKIT_BOX_ORDINAL_GROUP:
        valid_primitive = validUnit(value, FInteger|FNonNeg, true);
        break;
    case CSS_PROP__WEBKIT_BOX_SIZING:
        valid_primitive = id == CSS_VAL_BORDER_BOX || id == CSS_VAL_CONTENT_BOX;
        break;
    case CSS_PROP__WEBKIT_MARQUEE: {
        const int properties[5] = { CSS_PROP__WEBKIT_MARQUEE_DIRECTION, CSS_PROP__WEBKIT_MARQUEE_INCREMENT,
                                    CSS_PROP__WEBKIT_MARQUEE_REPETITION,
                                    CSS_PROP__WEBKIT_MARQUEE_STYLE, CSS_PROP__WEBKIT_MARQUEE_SPEED };
        return parseShorthand(propId, properties, 5, important);
    }
    case CSS_PROP__WEBKIT_MARQUEE_DIRECTION:
        if (id == CSS_VAL_FORWARDS || id == CSS_VAL_BACKWARDS || id == CSS_VAL_AHEAD ||
            id == CSS_VAL_REVERSE || id == CSS_VAL_LEFT || id == CSS_VAL_RIGHT || id == CSS_VAL_DOWN ||
            id == CSS_VAL_UP || id == CSS_VAL_AUTO)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_MARQUEE_INCREMENT:
        if (id == CSS_VAL_SMALL || id == CSS_VAL_LARGE || id == CSS_VAL_MEDIUM)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FLength|FPercent, strict);
        break;
    case CSS_PROP__WEBKIT_MARQUEE_STYLE:
        if (id == CSS_VAL_NONE || id == CSS_VAL_SLIDE || id == CSS_VAL_SCROLL || id == CSS_VAL_ALTERNATE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_MARQUEE_REPETITION:
        if (id == CSS_VAL_INFINITE)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FInteger|FNonNeg, strict);
        break;
    case CSS_PROP__WEBKIT_MARQUEE_SPEED:
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_SLOW || id == CSS_VAL_FAST)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FTime|FInteger|FNonNeg, strict);
        break;
    case CSS_PROP__WEBKIT_APP_REGION: // drag | no-drag (mapped onto ELEMENT | NONE)
        if (id == CSS_VAL_ELEMENT || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_USER_DRAG: // auto | none | element
        if (id == CSS_VAL_AUTO || id == CSS_VAL_NONE || id == CSS_VAL_ELEMENT)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_USER_MODIFY: // read-only | read-write
        if (id == CSS_VAL_READ_ONLY || id == CSS_VAL_READ_WRITE || id == CSS_VAL_READ_WRITE_PLAINTEXT_ONLY)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_USER_SELECT: // auto | none | text
        if (id == CSS_VAL_AUTO || id == CSS_VAL_NONE || id == CSS_VAL_TEXT)
            valid_primitive = true;
        break;
    case CSS_PROP_TEXT_OVERFLOW: // clip | ellipsis
        if (id == CSS_VAL_CLIP || id == CSS_VAL_ELLIPSIS)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_TRANSFORM:
        if (id == CSS_VAL_NONE)
            valid_primitive = true;
        else {
            PassRefPtr<CSSValue> val = parseTransform();
            if (val) {
                addProperty(propId, val, important);
                return true;
            }
            return false;
        }
        break;
    case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN:
    case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_X:
    case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_Y: {
        CSSValue *val1 = 0, *val2 = 0;
        int propId1, propId2;
        if (parseTransformOrigin(propId, propId1, propId2, val1, val2)) {
            addProperty(propId1, val1, important);
            if (val2)
                addProperty(propId2, val2, important);
            return true;
        }
        return false;
    }
    case CSS_PROP__WEBKIT_MARGIN_COLLAPSE: {
        const int properties[2] = { CSS_PROP__WEBKIT_MARGIN_TOP_COLLAPSE,
            CSS_PROP__WEBKIT_MARGIN_BOTTOM_COLLAPSE };
        if (num == 1) {
            ShorthandScope scope(this, CSS_PROP__WEBKIT_MARGIN_COLLAPSE);
            if (!parseValue(properties[0], important))
                return false;
            CSSValue* value = parsedProperties[numParsedProperties-1]->value();
            addProperty(properties[1], value, important);
            return true;
        }
        else if (num == 2) {
            ShorthandScope scope(this, CSS_PROP__WEBKIT_MARGIN_COLLAPSE);
            if (!parseValue(properties[0], important) || !parseValue(properties[1], important))
                return false;
            return true;
        }
        return false;
    }
    case CSS_PROP__WEBKIT_MARGIN_TOP_COLLAPSE:
    case CSS_PROP__WEBKIT_MARGIN_BOTTOM_COLLAPSE:
        if (id == CSS_VAL_COLLAPSE || id == CSS_VAL_SEPARATE || id == CSS_VAL_DISCARD)
            valid_primitive = true;
        break;
    case CSS_PROP_TEXT_LINE_THROUGH_MODE:
    case CSS_PROP_TEXT_OVERLINE_MODE:
    case CSS_PROP_TEXT_UNDERLINE_MODE:
        if (id == CSS_VAL_CONTINUOUS || id == CSS_VAL_SKIP_WHITE_SPACE)
            valid_primitive = true;
        break;
    case CSS_PROP_TEXT_LINE_THROUGH_STYLE:
    case CSS_PROP_TEXT_OVERLINE_STYLE:
    case CSS_PROP_TEXT_UNDERLINE_STYLE:
        if (id == CSS_VAL_NONE || id == CSS_VAL_SOLID || id == CSS_VAL_DOUBLE ||
            id == CSS_VAL_DASHED || id == CSS_VAL_DOT_DASH || id == CSS_VAL_DOT_DOT_DASH ||
            id == CSS_VAL_WAVE)
            valid_primitive = true;
        break;
    case CSS_PROP_TEXT_LINE_THROUGH_WIDTH:
    case CSS_PROP_TEXT_OVERLINE_WIDTH:
    case CSS_PROP_TEXT_UNDERLINE_WIDTH:
        if (id == CSS_VAL_AUTO || id == CSS_VAL_NORMAL || id == CSS_VAL_THIN ||
            id == CSS_VAL_MEDIUM || id == CSS_VAL_THICK)
            valid_primitive = true;
        else
            valid_primitive = !id && validUnit(value, FNumber|FLength|FPercent, strict);
        break;
    case CSS_PROP_RESIZE: // none | both | horizontal | vertical | auto
        if (id == CSS_VAL_NONE || id == CSS_VAL_BOTH || id == CSS_VAL_HORIZONTAL || id == CSS_VAL_VERTICAL || id == CSS_VAL_AUTO)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_COLUMN_COUNT:
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else
            valid_primitive = !id && validUnit(value, FInteger | FNonNeg, false);
        break;
    case CSS_PROP__WEBKIT_COLUMN_GAP:         // normal | <length>
        if (id == CSS_VAL_NORMAL)
            valid_primitive = true;
        else
            valid_primitive = validUnit(value, FLength, strict);
        break;
    case CSS_PROP__WEBKIT_COLUMN_WIDTH:         // auto | <length>
        if (id == CSS_VAL_AUTO)
            valid_primitive = true;
        else // Always parse this property in strict mode, since it would be ambiguous otherwise when used in the 'columns' shorthand property.
            valid_primitive = validUnit(value, FLength, true);
        break;
    // End of CSS3 properties

    // Apple specific properties.  These will never be standardized and are purely to
    // support custom WebKit-based Apple applications.
    case CSS_PROP__WEBKIT_LINE_CLAMP:
        valid_primitive = (!id && validUnit(value, FPercent, false));
        break;
    case CSS_PROP__WEBKIT_TEXT_SIZE_ADJUST:
        if (id == CSS_VAL_AUTO || id == CSS_VAL_NONE)
            valid_primitive = true;
        break;
    case CSS_PROP__WEBKIT_RTL_ORDERING:
        if (id == CSS_VAL_LOGICAL || id == CSS_VAL_VISUAL)
            valid_primitive = true;
        break;
    
    case CSS_PROP__WEBKIT_FONT_SIZE_DELTA:           // <length>
        valid_primitive = validUnit(value, FLength, strict);
        break;

    case CSS_PROP__WEBKIT_NBSP_MODE:     // normal | space
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_SPACE)
            valid_primitive = true;
        break;

    case CSS_PROP__WEBKIT_LINE_BREAK:   // normal | after-white-space
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_AFTER_WHITE_SPACE)
            valid_primitive = true;
        break;

    case CSS_PROP__WEBKIT_MATCH_NEAREST_MAIL_BLOCKQUOTE_COLOR:   // normal | match
        if (id == CSS_VAL_NORMAL || id == CSS_VAL_MATCH)
            valid_primitive = true;
        break;

    case CSS_PROP__WEBKIT_HIGHLIGHT:
        if (id == CSS_VAL_NONE || value->unit == CSSPrimitiveValue::CSS_STRING)
            valid_primitive = true;
        break;
    
    case CSS_PROP__WEBKIT_BORDER_FIT:
        if (id == CSS_VAL_BORDER || id == CSS_VAL_LINES)
            valid_primitive = true;
        break;
        
    case CSS_PROP__WEBKIT_TEXT_SECURITY:
        // disc | circle | square | none | inherit
        if (id == CSS_VAL_DISC || id == CSS_VAL_CIRCLE || id == CSS_VAL_SQUARE|| id == CSS_VAL_NONE)
            valid_primitive = true;
        break;

    case CSS_PROP__WEBKIT_DASHBOARD_REGION:                 // <dashboard-region> | <dashboard-region> 
        if (value->unit == Value::QFunction || id == CSS_VAL_NONE)
            return parseDashboardRegions(propId, important);
        break;
    // End Apple-specific properties

        /* shorthand properties */
    case CSS_PROP_BACKGROUND:
        // ['background-color' || 'background-image' || 'background-size' || 'background-repeat' ||
        // 'background-attachment' || 'background-position'] | inherit
        return parseBackgroundShorthand(important);
    case CSS_PROP_BORDER:
        // [ 'border-width' || 'border-style' || <color> ] | inherit
    {
        const int properties[3] = { CSS_PROP_BORDER_WIDTH, CSS_PROP_BORDER_STYLE,
                                    CSS_PROP_BORDER_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_BORDER_TOP:
        // [ 'border-top-width' || 'border-style' || <color> ] | inherit
    {
        const int properties[3] = { CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_TOP_STYLE,
                                    CSS_PROP_BORDER_TOP_COLOR};
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_BORDER_RIGHT:
        // [ 'border-right-width' || 'border-style' || <color> ] | inherit
    {
        const int properties[3] = { CSS_PROP_BORDER_RIGHT_WIDTH, CSS_PROP_BORDER_RIGHT_STYLE,
                                    CSS_PROP_BORDER_RIGHT_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_BORDER_BOTTOM:
        // [ 'border-bottom-width' || 'border-style' || <color> ] | inherit
    {
        const int properties[3] = { CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_BOTTOM_STYLE,
                                    CSS_PROP_BORDER_BOTTOM_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_BORDER_LEFT:
        // [ 'border-left-width' || 'border-style' || <color> ] | inherit
    {
        const int properties[3] = { CSS_PROP_BORDER_LEFT_WIDTH, CSS_PROP_BORDER_LEFT_STYLE,
                                    CSS_PROP_BORDER_LEFT_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_OUTLINE:
        // [ 'outline-color' || 'outline-style' || 'outline-width' ] | inherit
    {
        const int properties[3] = { CSS_PROP_OUTLINE_WIDTH, CSS_PROP_OUTLINE_STYLE,
                                    CSS_PROP_OUTLINE_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP_BORDER_COLOR:
        // <color>{1,4} | inherit
    {
        const int properties[4] = { CSS_PROP_BORDER_TOP_COLOR, CSS_PROP_BORDER_RIGHT_COLOR,
                                    CSS_PROP_BORDER_BOTTOM_COLOR, CSS_PROP_BORDER_LEFT_COLOR };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_GAP:
        /* <row-gap> <column-gap>?  (one value: both axes) */
    {
        int num = inShorthand() ? 1 : valueList->size();

        if (num != 1 && num != 2)
            return false;

        ShorthandScope scope(this, propId);

        if (!parseValue(CSS_PROP_ROW_GAP, important))
            return false;

        if (num == 2) {
            if (!parseValue(CSS_PROP_COLUMN_GAP, important))
                return false;
        } else {
            CSSValue* value = parsedProperties[numParsedProperties - 1]->value();

            m_implicitShorthand = true;
            addProperty(CSS_PROP_COLUMN_GAP, value, important);
            m_implicitShorthand = false;
        }

        return true;
    }
    case CSS_PROP_BORDER_WIDTH:
        // <border-width>{1,4} | inherit
    {
        const int properties[4] = { CSS_PROP_BORDER_TOP_WIDTH, CSS_PROP_BORDER_RIGHT_WIDTH,
                                    CSS_PROP_BORDER_BOTTOM_WIDTH, CSS_PROP_BORDER_LEFT_WIDTH };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_BORDER_STYLE:
        // <border-style>{1,4} | inherit
    {
        const int properties[4] = { CSS_PROP_BORDER_TOP_STYLE, CSS_PROP_BORDER_RIGHT_STYLE,
                                    CSS_PROP_BORDER_BOTTOM_STYLE, CSS_PROP_BORDER_LEFT_STYLE };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_MARGIN:
        // <margin-width>{1,4} | inherit
    {
        const int properties[4] = { CSS_PROP_MARGIN_TOP, CSS_PROP_MARGIN_RIGHT,
                                    CSS_PROP_MARGIN_BOTTOM, CSS_PROP_MARGIN_LEFT };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_PADDING:
        // <padding-width>{1,4} | inherit
    {
        const int properties[4] = { CSS_PROP_PADDING_TOP, CSS_PROP_PADDING_RIGHT,
                                    CSS_PROP_PADDING_BOTTOM, CSS_PROP_PADDING_LEFT };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_INSET: {
        const int properties[4] = { CSS_PROP_TOP, CSS_PROP_RIGHT,
                                    CSS_PROP_BOTTOM, CSS_PROP_LEFT };
        return parse4Values(propId, properties, important);
    }
    case CSS_PROP_FONT:
        // [ [ 'font-style' || 'font-variant' || 'font-weight' ]? 'font-size' [ / 'line-height' ]?
        // 'font-family' ] | caption | icon | menu | message-box | small-caption | status-bar | inherit
        if (id >= CSS_VAL_CAPTION && id <= CSS_VAL_STATUS_BAR)
            valid_primitive = true;
        else
            return parseFont(important);
        break;
    case CSS_PROP_LIST_STYLE:
    {
        const int properties[3] = { CSS_PROP_LIST_STYLE_TYPE, CSS_PROP_LIST_STYLE_POSITION,
                                    CSS_PROP_LIST_STYLE_IMAGE };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP__WEBKIT_COLUMNS: {
        const int properties[2] = { CSS_PROP__WEBKIT_COLUMN_WIDTH, CSS_PROP__WEBKIT_COLUMN_COUNT };
        return parseShorthand(propId, properties, 2, important);
    }
    case CSS_PROP__WEBKIT_COLUMN_RULE: {
        const int properties[3] = { CSS_PROP__WEBKIT_COLUMN_RULE_WIDTH, CSS_PROP__WEBKIT_COLUMN_RULE_STYLE,
                                    CSS_PROP__WEBKIT_COLUMN_RULE_COLOR };
        return parseShorthand(propId, properties, 3, important);
    }
    case CSS_PROP__WEBKIT_TEXT_STROKE: {
        const int properties[2] = { CSS_PROP__WEBKIT_TEXT_STROKE_WIDTH, CSS_PROP__WEBKIT_TEXT_STROKE_COLOR };
        return parseShorthand(propId, properties, 2, important);
    }
    case CSS_PROP_INVALID:
        return false;
    case CSS_PROP_FONT_STRETCH:
    case CSS_PROP_PAGE:
    case CSS_PROP_TEXT_LINE_THROUGH:
    case CSS_PROP_TEXT_OVERLINE:
    case CSS_PROP_TEXT_UNDERLINE:
        return false;
#if ENABLE(SVG)
    default:
        return parseSVGValue(propId, important);
#endif
    }

    if (valid_primitive) {
        if (id != 0)
            parsedValue = new CSSPrimitiveValue(id);
        else if (value->unit == CSSPrimitiveValue::CSS_STRING)
            parsedValue = new CSSPrimitiveValue(domString(value->string), (CSSPrimitiveValue::UnitTypes) value->unit);
        else if (value->unit >= CSSPrimitiveValue::CSS_NUMBER && value->unit <= CSSPrimitiveValue::CSS_KHZ)
            parsedValue = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes) value->unit);
        else if (value->unit >= Value::Q_EMS)
            parsedValue = new CSSQuirkPrimitiveValue(value->fValue, CSSPrimitiveValue::CSS_EMS);
        valueList->next();
    }
    if (parsedValue) {
        if (!valueList->current() || inShorthand()) {
            addProperty(propId, parsedValue, important);
            return true;
        }
        delete parsedValue;
    }
    return false;
}

void CSSParser::addBackgroundValue(CSSValue*& lval, CSSValue* rval)
{
    if (lval) {
        if (lval->isValueList())
            static_cast<CSSValueList*>(lval)->append(rval);
        else {
            CSSValue* oldVal = lval;
            CSSValueList* list = new CSSValueList();
            lval = list;
            list->append(oldVal);
            list->append(rval);
        }
    }
    else
        lval = rval;
}

bool CSSParser::parseBackgroundShorthand(bool important)
{
    // Position must come before color in this array because a plain old "0" is a legal color
    // in quirks mode but it's usually the X coordinate of a position.
    const int properties[] = { CSS_PROP_BACKGROUND_IMAGE, CSS_PROP_BACKGROUND_REPEAT,
        CSS_PROP_BACKGROUND_ATTACHMENT, CSS_PROP_BACKGROUND_POSITION,
        CSS_PROP__WEBKIT_BACKGROUND_SIZE,
        CSS_PROP__WEBKIT_BACKGROUND_ORIGIN,
        CSS_PROP__WEBKIT_BACKGROUND_CLIP, CSS_PROP_BACKGROUND_COLOR };
    const int numProperties = sizeof(properties) / sizeof(properties[0]);
    
    ShorthandScope scope(this, CSS_PROP_BACKGROUND);

    bool parsedProperty[numProperties] = { false }; // compiler will repeat false as necessary
    CSSValue* values[numProperties] = { 0 }; // compiler will repeat 0 as necessary
    CSSValue* positionYValue = 0;
    int i;

    while (valueList->current()) {
        Value* val = valueList->current();
        /* `background: url() 0 0 / 16px 16px`: the slash only separates the
         * position from the size, it is not a value of its own. */
        if (val->unit == Value::Operator && val->iValue == '/') {
            valueList->next();
            continue;
        }
        if (val->unit == Value::Operator && val->iValue == ',') {
            // We hit the end.  Fill in all remaining values with the initial value.
            valueList->next();
            for (i = 0; i < numProperties; ++i) {
                if (properties[i] == CSS_PROP_BACKGROUND_COLOR && parsedProperty[i])
                    // Color is not allowed except as the last item in a list.  Reject the entire
                    // property.
                    goto fail;

                if (!parsedProperty[i] && properties[i] != CSS_PROP_BACKGROUND_COLOR) {
                    addBackgroundValue(values[i], new CSSInitialValue(true));
                    if (properties[i] == CSS_PROP_BACKGROUND_POSITION)
                        addBackgroundValue(positionYValue, new CSSInitialValue(true));
                }
                parsedProperty[i] = false;
            }
            if (!valueList->current())
                break;
        }
        
        bool found = false;
        for (i = 0; !found && i < numProperties; ++i) {
            if (!parsedProperty[i]) {
                CSSValue *val1 = 0, *val2 = 0;
                int propId1, propId2;
                if (parseBackgroundProperty(properties[i], propId1, propId2, val1, val2)) {
                    parsedProperty[i] = found = true;
                    addBackgroundValue(values[i], val1);
                    if (properties[i] == CSS_PROP_BACKGROUND_POSITION)
                        addBackgroundValue(positionYValue, val2);
                }
            }
        }

        // if we didn't find at least one match, this is an
        // invalid shorthand and we have to ignore it
        if (!found)
            goto fail;
    }
    
    // Fill in any remaining properties with the initial value.
    for (i = 0; i < numProperties; ++i) {
        if (!parsedProperty[i]) {
            addBackgroundValue(values[i], new CSSInitialValue(true));
            if (properties[i] == CSS_PROP_BACKGROUND_POSITION)
                addBackgroundValue(positionYValue, new CSSInitialValue(true));
        }
    }

    /* One <box> value in the `background` shorthand sets BOTH origin and clip
     * (the first of two sets origin, the second clip - hence ORIGIN is parsed
     * before CLIP above). A layer that specified only one box therefore has a
     * real origin/clip and an implicit initial for the other; copy the real
     * one so `background: linear-gradient(...) border-box` clips and positions
     * in the border box, like Chrome. */
    {
        int originIndex = -1, clipIndex = -1;
        for (i = 0; i < numProperties; ++i) {
            if (properties[i] == CSS_PROP__WEBKIT_BACKGROUND_ORIGIN)
                originIndex = i;
            else if (properties[i] == CSS_PROP__WEBKIT_BACKGROUND_CLIP)
                clipIndex = i;
        }
        if (originIndex >= 0 && clipIndex >= 0 && values[originIndex] && values[clipIndex]) {
            CSSValueList* originList = 0;
            CSSValueList* clipList = 0;
            if (values[originIndex]->isValueList())
                originList = static_cast<CSSValueList*>(values[originIndex]);
            else {
                originList = new CSSValueList;
                originList->append(values[originIndex]);
                values[originIndex] = originList;
            }
            if (values[clipIndex]->isValueList())
                clipList = static_cast<CSSValueList*>(values[clipIndex]);
            else {
                clipList = new CSSValueList;
                clipList->append(values[clipIndex]);
                values[clipIndex] = clipList;
            }

            if (originList->length() == clipList->length()) {
                CSSValueList* rebuiltClip = new CSSValueList;
                for (unsigned j = 0; j < clipList->length(); ++j) {
                    CSSValue* originValue = originList->item(j);
                    CSSValue* clipValue = clipList->item(j);
                    if (originValue && clipValue
                        && originValue->cssValueType() != CSSValue::CSS_INITIAL
                        && clipValue->cssValueType() == CSSValue::CSS_INITIAL
                        && originValue->isPrimitiveValue())
                        rebuiltClip->append(new CSSPrimitiveValue(static_cast<CSSPrimitiveValue*>(originValue)->getIdent()));
                    else
                        rebuiltClip->append(clipValue);
                }
                delete values[clipIndex];
                values[clipIndex] = rebuiltClip;
            }
        }
    }
    
    // Now add all of the properties we found.
    for (i = 0; i < numProperties; i++) {
        if (properties[i] == CSS_PROP_BACKGROUND_POSITION) {
            addProperty(CSS_PROP_BACKGROUND_POSITION_X, values[i], important);
            addProperty(CSS_PROP_BACKGROUND_POSITION_Y, positionYValue, important);
        }
        else
            addProperty(properties[i], values[i], important);
    }
    
    return true;

fail:
    for (int k = 0; k < numProperties; k++)
        delete values[k];
    delete positionYValue;
    return false;
}

/* `border-radius: <h1> [<h2> <h3> <h4>]? [/ <v1> [<v2> <v3> <v4>]?]?`
 *
 * The 2008 code reused the *single corner* syntax here: the shorthand only
 * accepted one or two values and stored them as one corner's horizontal and
 * vertical radius, so `border-radius: 8px 8px 0 0` became four 8x8/8x0
 * corners, and the `a / b` (elliptical) form was rejected outright. Sites
 * round one or two corners only, so the four-value list and the slash are
 * parsed properly here and each corner property gets its own pair. */
bool CSSParser::parseBorderRadiusShorthand(bool important)
{
    struct Radius {
        double value;
        int unit;
    };
    Radius horizontal[4];
    Radius vertical[4];
    int horizontalCount = 0;
    int verticalCount = 0;
    bool afterSlash = false;

    while (Value* value = valueList->current()) {
        if (value->unit == Value::Operator && value->iValue == '/') {
            if (afterSlash || !horizontalCount || verticalCount)
                return false;
            afterSlash = true;
            valueList->next();
            continue;
        }

        if (!validUnit(value, FLength, strict))
            return false;

        if (afterSlash) {
            if (verticalCount == 4)
                return false;
            vertical[verticalCount].value = value->fValue;
            vertical[verticalCount].unit = value->unit;
            ++verticalCount;
        } else {
            if (horizontalCount == 4)
                return false;
            horizontal[horizontalCount].value = value->fValue;
            horizontal[horizontalCount].unit = value->unit;
            ++horizontalCount;
        }

        valueList->next();
    }

    if (!horizontalCount || (afterSlash && !verticalCount))
        return false;

    if (!verticalCount) {
        for (int i = 0; i < horizontalCount; ++i)
            vertical[i] = horizontal[i];
        verticalCount = horizontalCount;
    }

    /* 1-4 values expand over the corners the way CSS defines it:
     *   1 -> all four; 2 -> TL/BR + TR/BL; 3 -> TL, TR/BL, BR; 4 -> TL TR BR BL */
    static const int expansion[4][4] = {
        { 0, 0, 0, 0 },
        { 0, 1, 0, 1 },
        { 0, 1, 2, 1 },
        { 0, 1, 2, 3 }
    };
    static const int cornerProperties[4] = {
        CSS_PROP__WEBKIT_BORDER_TOP_LEFT_RADIUS,
        CSS_PROP__WEBKIT_BORDER_TOP_RIGHT_RADIUS,
        CSS_PROP__WEBKIT_BORDER_BOTTOM_RIGHT_RADIUS,
        CSS_PROP__WEBKIT_BORDER_BOTTOM_LEFT_RADIUS
    };

    for (int corner = 0; corner < 4; ++corner) {
        int h = expansion[horizontalCount - 1][corner];
        int v = expansion[verticalCount - 1][corner];
        CSSPrimitiveValue* width = new CSSPrimitiveValue(horizontal[h].value,
                                                         (CSSPrimitiveValue::UnitTypes)horizontal[h].unit);
        CSSPrimitiveValue* height = width;

        if (vertical[v].value != horizontal[h].value || vertical[v].unit != horizontal[h].unit)
            height = new CSSPrimitiveValue(vertical[v].value, (CSSPrimitiveValue::UnitTypes)vertical[v].unit);

        addProperty(cornerProperties[corner], new CSSPrimitiveValue(new Pair(width, height)), important);
    }

    return true;
}

/* `flex: <grow> <shrink>? || <basis>` (CSS Flexible Box Layout 1). The engine
 * has no flex-basis/flex-shrink properties of its own, so the shorthand expands
 * into -webkit-box-flex (what RenderFlexibleBox already consumes) plus the two
 * properties added for wrapping layouts. Omitted parts follow the spec:
 * `flex: 1` is 1 1 0%, `flex: auto` is 1 1 auto, `flex: none` is 0 0 auto. */
bool CSSParser::parseFlexShorthand(bool important)
{
    if (!valueList)
        return false;

    float numbers[2] = { 0.0f, 0.0f };
    int numNumbers = 0;
    bool gotBasis = false;
    Length basis(Auto);

    while (Value* v = valueList->current()) {
        if (v->unit == CSSPrimitiveValue::CSS_NUMBER) {
            if (numNumbers >= 2) {
                /* `flex: 1 1 0`: a unitless trailing zero is the basis. */
                if (v->fValue == 0.0) {
                    basis = Length(0, Fixed);
                    gotBasis = true;
                    valueList->next();
                    continue;
                }
                return false;
            }
            numbers[numNumbers++] = (float)v->fValue;
        } else if (v->unit == CSSPrimitiveValue::CSS_IDENT) {
            String word = domString(v->string).lower();

            if (word == "auto") {
                basis = Length(Auto);
            } else if (word == "none") {
                numbers[0] = numbers[1] = 0.0f;
                numNumbers = 2;
                basis = Length(Auto);
            } else {
                return false;
            }
            gotBasis = true;
        } else if (v->unit == CSSPrimitiveValue::CSS_PX) {
            basis = Length((int)(v->fValue + 0.5f), Fixed);
            gotBasis = true;
        } else if (v->unit == CSSPrimitiveValue::CSS_PERCENTAGE) {
            basis = Length(v->fValue, Percent);
            gotBasis = true;
        } else if (v->unit == CSSPrimitiveValue::CSS_DIMENSION) {
            /* `flex: 1 1 calc(50% - 4px)`: the stylesheet rewriter turned the
             * calc() into an encoded dimension token (0agbcalcP…), which the
             * longhand path decodes right before parseValue(). The shorthand
             * has its own loop, so decode it here into Length(Calculated);
             * RenderFlexibleBox already resolves that with calcValue(). */
            double percent = 0;
            int px = 0;

            if (!calcFromDimensionToken(v->string, percent, px))
                return false;

            basis = Length(percent, px);
            gotBasis = true;
        } else {
            return false;
        }
        valueList->next();
    }

    if (!numNumbers && !gotBasis)
        return false;

    float grow = numNumbers > 0 ? numbers[0] : 1.0f;
    float shrink = numNumbers > 1 ? numbers[1] : 1.0f;

    if (!gotBasis)
        basis = Length(0.0, Percent);

    ShorthandScope scope(this, CSS_PROP_FLEX);
    addProperty(CSS_PROP__WEBKIT_BOX_FLEX, new CSSPrimitiveValue(grow, CSSPrimitiveValue::CSS_NUMBER), important);
    addProperty(CSS_PROP_FLEX_SHRINK, new CSSPrimitiveValue(shrink, CSSPrimitiveValue::CSS_NUMBER), important);
    if (basis.isAuto())
        addProperty(CSS_PROP_FLEX_BASIS, new CSSPrimitiveValue(CSS_VAL_AUTO), important);
    else if (basis.isPercent())
        addProperty(CSS_PROP_FLEX_BASIS, new CSSPrimitiveValue(basis.percent(), CSSPrimitiveValue::CSS_PERCENTAGE), important);
    else if (basis.type() == Calculated)
        addProperty(CSS_PROP_FLEX_BASIS, new CSSPrimitiveValue(basis.calcPercent(), basis.calcPx()), important);
    else
        addProperty(CSS_PROP_FLEX_BASIS, new CSSPrimitiveValue(basis.value(), CSSPrimitiveValue::CSS_PX), important);
    return true;
}

bool CSSParser::parseShorthand(int propId, const int *properties, int numProperties, bool important)
{
    // We try to match as many properties as possible
    // We set up an array of booleans to mark which property has been found,
    // and we try to search for properties until it makes no longer any sense.
    ShorthandScope scope(this, propId);

    bool found = false;
    bool fnd[6]; // Trust me ;)
    for (int i = 0; i < numProperties; i++)
        fnd[i] = false;

    while (valueList->current()) {
        found = false;
        for (int propIndex = 0; !found && propIndex < numProperties; ++propIndex) {
            if (!fnd[propIndex]) {
                if (parseValue(properties[propIndex], important))
                    fnd[propIndex] = found = true;
            }
        }

        // if we didn't find at least one match, this is an
        // invalid shorthand and we have to ignore it
        if (!found)
            return false;
    }
    
    // Fill in any remaining properties with the initial value.
    m_implicitShorthand = true;
    for (int i = 0; i < numProperties; ++i) {
        if (!fnd[i])
            addProperty(properties[i], new CSSInitialValue(true), important);
    }
    m_implicitShorthand = false;

    return true;
}

bool CSSParser::parse4Values(int propId, const int *properties,  bool important)
{
    /* From the CSS 2 specs, 8.3
     * If there is only one value, it applies to all sides. If there are two values, the top and
     * bottom margins are set to the first value and the right and left margins are set to the second.
     * If there are three values, the top is set to the first value, the left and right are set to the
     * second, and the bottom is set to the third. If there are four values, they apply to the top,
     * right, bottom, and left, respectively.
     */
    
    int num = inShorthand() ? 1 : valueList->size();
    
    ShorthandScope scope(this, propId);

    // the order is top, right, bottom, left
    switch (num) {
        case 1: {
            if (!parseValue(properties[0], important))
                return false;
            CSSValue *value = parsedProperties[numParsedProperties-1]->value();
            m_implicitShorthand = true;
            addProperty(properties[1], value, important);
            addProperty(properties[2], value, important);
            addProperty(properties[3], value, important);
            m_implicitShorthand = false;
            break;
        }
        case 2: {
            if (!parseValue(properties[0], important) || !parseValue(properties[1], important))
                return false;
            CSSValue *value = parsedProperties[numParsedProperties-2]->value();
            m_implicitShorthand = true;
            addProperty(properties[2], value, important);
            value = parsedProperties[numParsedProperties-2]->value();
            addProperty(properties[3], value, important);
            m_implicitShorthand = false;
            break;
        }
        case 3: {
            if (!parseValue(properties[0], important) || !parseValue(properties[1], important) || !parseValue(properties[2], important))
                return false;
            CSSValue *value = parsedProperties[numParsedProperties-2]->value();
            m_implicitShorthand = true;
            addProperty(properties[3], value, important);
            m_implicitShorthand = false;
            break;
        }
        case 4: {
            if (!parseValue(properties[0], important) || !parseValue(properties[1], important) ||
                !parseValue(properties[2], important) || !parseValue(properties[3], important))
                return false;
            break;
        }
        default: {
            return false;
        }
    }
    
    return true;
}

// [ <string> | <uri> | <counter> | attr(X) | open-quote | close-quote | no-open-quote | no-close-quote ]+ | inherit
// in CSS 2.1 this got somewhat reduced:
// [ <string> | attr(X) | open-quote | close-quote | no-open-quote | no-close-quote ]+ | inherit
bool CSSParser::parseContent(int propId, bool important)
{
    RefPtr<CSSValueList> values = new CSSValueList;
    Value* first = valueList->current();

    /* content: normal | none - no generated content at all. Both are keywords,
     * not lists; without this the declaration was dropped and the computed
     * value stayed at the initial `normal`, which is not the same thing for a
     * pseudo element that already had content. */
    if (first && first->unit == CSSPrimitiveValue::CSS_IDENT &&
        (first->id == CSS_VAL_NORMAL || first->id == CSS_VAL_NONE)) {
        addProperty(propId, new CSSPrimitiveValue(first->id), important);
        valueList->next();
        return true;
    }

    while (Value* val = valueList->current()) {
        RefPtr<CSSValue> parsedValue;
        if (val->unit == CSSPrimitiveValue::CSS_URI) {
            // url
            String value = parseURL(domString(val->string));
            parsedValue = new CSSImageValue(
                String(KURL(styleElement->baseURL().deprecatedString(), value.deprecatedString()).url()), styleElement);
        } else if (val->unit == Value::QFunction) {
            // attr(X) | counter(X [,Y]) | counters(X, Y, [,Z])
            ValueList *args = val->function->args;
            String fname = domString(val->function->name).lower();
            if (!args)
                return false;
            if (fname == "attr(") {
                if (args->size() != 1)
                    return false;
                Value* a = args->current();
                String attrName = domString(a->string);
                if (document()->isHTMLDocument())
                    attrName = attrName.lower();
                parsedValue = new CSSPrimitiveValue(attrName, CSSPrimitiveValue::CSS_ATTR);
            } else if (fname == "counter(") {
                parsedValue = parseCounterContent(args, false);
                if (!parsedValue) return false;
            } else if (fname == "counters(") {
                parsedValue = parseCounterContent(args, true);
                if (!parsedValue)
                    return false;
            } else
                return false;
        } else if (val->unit == CSSPrimitiveValue::CSS_IDENT) {
            /* open-quote | close-quote | no-open-quote | no-close-quote.
             * The renderer here has no quote generation (ContentData has no
             * OPEN_QUOTE/etc. type), so these stay inert primitives that
             * CSSStyleSelector ignores - but they have to parse, or a
             * `content: open-quote` declaration vanishes entirely. */
            if (val->id == CSS_VAL_OPEN_QUOTE || val->id == CSS_VAL_CLOSE_QUOTE ||
                val->id == CSS_VAL_NO_OPEN_QUOTE || val->id == CSS_VAL_NO_CLOSE_QUOTE)
                parsedValue = new CSSPrimitiveValue(val->id);
        } else if (val->unit == CSSPrimitiveValue::CSS_STRING) {
            parsedValue = new CSSPrimitiveValue(domString(val->string), CSSPrimitiveValue::CSS_STRING);
        }
        if (!parsedValue)
            break;
        values->append(parsedValue.release());
        valueList->next();
    }

    if (values->length()) {
        addProperty(propId, values.release(), important);
        valueList->next();
        return true;
    }

    return false;
}

// quotes: [ <string> <string> ]+ | none | auto | inherit
bool CSSParser::parseQuotes(int propId, bool important)
{
    RefPtr<CSSValueList> values = new CSSValueList;
    bool needSecond = false;

    while (Value* val = valueList->current()) {
        if (val->unit != CSSPrimitiveValue::CSS_STRING)
            return false;

        values->append(new CSSPrimitiveValue(domString(val->string), CSSPrimitiveValue::CSS_STRING));
        needSecond = !needSecond;
        valueList->next();
    }

    // An odd number of strings is not a list of pairs.
    if (needSecond || !values->length())
        return false;

    addProperty(propId, values.release(), important);
    return true;
}

CSSValue* CSSParser::parseBackgroundColor()
{
    int id = valueList->current()->id;
    if (id == CSS_VAL__WEBKIT_TEXT || (id >= CSS_VAL_AQUA && id <= CSS_VAL_WINDOWTEXT) || id == CSS_VAL_MENU ||
        (id >= CSS_VAL_GREY && id < CSS_VAL__WEBKIT_TEXT && !strict))
       return new CSSPrimitiveValue(id);
    return parseColor();
}

/* Parses linear-gradient()/repeating-linear-gradient()/radial-gradient().
 *
 * The argument list is snapshotted into a vector and parsed by index: the
 * previous version walked the shared ValueList cursor, so a mis-parse left the
 * shorthand parser in a bad state and CSS dropped the whole `background`
 * declaration. Unknown prefixes are now skipped instead of failing the value. */
CSSValue* CSSParser::parseGradientFunction(Value* functionValue)
{
    ValueList* args;
    Vector<Value*> tokens;
    CSSGradientValue* gradient;
    String fname;
    bool radial;
    bool legacyKeyword;
    unsigned i = 0;
    float centerX = 0.5f, centerY = 0.5f;

    if (!functionValue || !functionValue->function)
        return 0;

    args = functionValue->function->args;
    if (!args)
        return 0;

    for (unsigned k = 0; k < args->size(); ++k) {
        Value* token = args->valueAt(k);
        if (token)
            tokens.append(token);
    }

    if (!tokens.size())
        return 0;

    fname = domString(functionValue->function->name).lower();
    /* -webkit-radial-gradient(): the prefix is in front of "radial", so a
     * startsWith("radial") test missed it and the value was parsed as a linear
     * gradient (wrong geometry, no centre). */
    radial = fname.find(String("radial")) >= 0;

    /* Other engines' prefixed gradients are invalid in Chrome and must be
     * invalid here too: treating them as an image let a declaration Chrome
     * ignores win the cascade. */
    if (fname.startsWith(String("-moz-")) || fname.startsWith(String("-o-"))
        || fname.startsWith(String("-ms-")))
        return 0;

    /* Which grammar: Chrome keeps the 2011 form (a bare `top`/`left` instead of
     * `to top`) only under the -webkit- prefix. The unprefixed
     * `linear-gradient(top, …)` is invalid there (devtools flags it), so
     * rejecting it is what makes the cascade land on the same declaration as
     * Chrome - 163's nav rule ends with exactly that value (R195). */
    legacyKeyword = fname.startsWith(String("-webkit-"));

    gradient = new CSSGradientValue();
    if (radial)
        gradient->setType(CSSGradientValue::Radial);
    gradient->setRepeating(fname.startsWith(String("repeating-")));

    /* ---- prefix: angle / "to <sides>" for linear, shape/size/"at" for radial */
    while (i < tokens.size()) {
        Value* token = tokens[i];

        if (token->unit == Value::Operator && token->iValue == ',') {
            ++i;
            continue;
        }

        if (!radial && token->unit == CSSPrimitiveValue::CSS_DEG) {
            gradient->setAngle((float)token->fValue);
            ++i;
            continue;
        }

        if (token->unit != CSSPrimitiveValue::CSS_IDENT)
            break;

        {
            String word = domString(token->string).lower();

            if (!radial && word == "to") {
                bool horizontal = false, vertical = false, toRight = false, toBottom = false;

                ++i;
                while (i < tokens.size()) {
                    Value* side = tokens[i];
                    String dir;

                    if (side->unit != CSSPrimitiveValue::CSS_IDENT)
                        break;

                    dir = domString(side->string).lower();
                    if (dir == "left") { horizontal = true; toRight = false; }
                    else if (dir == "right") { horizontal = true; toRight = true; }
                    else if (dir == "top") { vertical = true; toBottom = false; }
                    else if (dir == "bottom") { vertical = true; toBottom = true; }
                    else break;
                    ++i;
                }

                if (horizontal && vertical)
                    gradient->setAngle(toRight ? (toBottom ? 135.0f : 45.0f) : (toBottom ? 225.0f : 315.0f));
                else if (horizontal)
                    gradient->setAngle(toRight ? 90.0f : 270.0f);
                else if (vertical)
                    gradient->setAngle(toBottom ? 180.0f : 0.0f);
                continue;
            }

            if (radial && word == "at") {
                ++i;

                if (i < tokens.size()) {
                    Value* c = tokens[i];

                    if (c->unit == CSSPrimitiveValue::CSS_IDENT) {
                        String cxw = domString(c->string).lower();

                        if (cxw == "left") centerX = 0.0f;
                        else if (cxw == "right") centerX = 1.0f;
                        else if (cxw == "center") centerX = 0.5f;
                        ++i;
                    } else if (c->unit == CSSPrimitiveValue::CSS_PERCENTAGE) {
                        centerX = (float)(c->fValue / 100.0);
                        ++i;
                    }
                }

                if (i < tokens.size()) {
                    Value* c = tokens[i];

                    if (c->unit == CSSPrimitiveValue::CSS_IDENT) {
                        String cyw = domString(c->string).lower();

                        if (cyw == "top") centerY = 0.0f;
                        else if (cyw == "bottom") centerY = 1.0f;
                        else if (cyw == "center") centerY = 0.5f;
                        ++i;
                    } else if (c->unit == CSSPrimitiveValue::CSS_PERCENTAGE) {
                        centerY = (float)(c->fValue / 100.0);
                        ++i;
                    }
                }
                continue;
            }

            if (radial && (word == "circle" || word == "ellipse" || word == "closest-side"
                           || word == "farthest-side" || word == "closest-corner"
                           || word == "farthest-corner" || word == "contain" || word == "cover")) {
                ++i;
                continue;
            }

            /* 2011 linear syntax: a bare side keyword names where the gradient
             * STARTS, so `top` is `to bottom` (180deg) and `left` is `to right`
             * (90deg). Only the -webkit- name accepts it; the unprefixed
             * function is invalid (see legacyKeyword above). The same keyword is
             * only valid for radial as `at <position>`, handled above. */
            if (word == "top" || word == "bottom" || word == "left"
                || word == "right" || word == "center") {
                if (!legacyKeyword || radial)
                    return 0;

                if (word == "left")
                    gradient->setAngle(90.0f);
                else if (word == "right")
                    gradient->setAngle(270.0f);
                else if (word == "top")
                    gradient->setAngle(180.0f);
                else if (word == "bottom")
                    gradient->setAngle(0.0f);

                ++i;
                continue;
            }
        }

        break;   /* a colour stop starts here */
    }

    gradient->setCenter(centerX, centerY);

    /* ---- colour stops: <colour> [<percentage>] */
    while (i < tokens.size()) {
        Value* token = tokens[i];
        RGBA32 rgba = 0;

        if (token->unit == Value::Operator && token->iValue == ',') {
            ++i;
            continue;
        }

        if (!parseColorFromValue(token, rgba, false)) {
            /* Skip what we do not understand rather than dropping the value. */
            ++i;
            continue;
        }

        {
            CSSGradientValue::Stop stop;
            stop.offset = -1.0f;
            stop.color = Color(rgba);
            ++i;

            if (i < tokens.size() && tokens[i]->unit == CSSPrimitiveValue::CSS_PERCENTAGE) {
                stop.offset = (float)(tokens[i]->fValue / 100.0);
                ++i;
            }

            gradient->addStop(stop);
        }
    }

    if (gradient->stops().size() < 2) {
        delete gradient;
        return 0;
    }

    /* Distribute the stops that had no explicit position, keeping order. */
    {
        Vector<CSSGradientValue::Stop>& stops = gradient->mutableStops();
        unsigned count = stops.size();

        /* CSS Images 3: the first and the last stop default to the ends of the
         * gradient; only the unknown ones in between are spread over the gap.
         * Spreading every unknown stop the same way put the first colour at
         * 1/(n+1) instead of 0. */
        if (stops[0].offset < 0.0f)
            stops[0].offset = 0.0f;
        if (stops[count - 1].offset < 0.0f)
            stops[count - 1].offset = 1.0f;

        float last = stops[0].offset;

        for (unsigned s = 1; s < count; ++s) {
            if (stops[s].offset >= 0.0f) {
                last = stops[s].offset;
                continue;
            }

            {
                unsigned j = s;
                unsigned unknown = 0;

                while (j < count && stops[j].offset < 0.0f) {
                    ++unknown;
                    ++j;
                }

                {
                    float target = (j < count) ? stops[j].offset : 1.0f;
                    float step = unknown ? (target - last) / (unknown + 1) : 0.0f;

                    for (unsigned k = s; k < j; ++k)
                        stops[k].offset = last + step * (k - s + 1);
                    last = stops[j - 1].offset;
                    s = j - 1;
                }
            }
        }

        /* Clamp, and keep the list non-decreasing (a stop placed before its
         * predecessor is resolved to the predecessor's position). */
        {
            float prev = 0.0f;

            for (unsigned s = 0; s < count; ++s) {
                if (stops[s].offset < 0.0f)
                    stops[s].offset = 0.0f;
                if (stops[s].offset > 1.0f)
                    stops[s].offset = 1.0f;
                if (stops[s].offset < prev)
                    stops[s].offset = prev;
                prev = stops[s].offset;
            }
        }
    }

    if (getenv("AGB_CSS_DEBUG"))
        fprintf(stderr, "[grad] ok radial=%d stops=%d angle=%.1f center=%.2f,%.2f\n",
                radial ? 1 : 0, (int)gradient->stops().size(),
                gradient->angle(), centerX, centerY);

    return gradient;
}
bool CSSParser::parseBackgroundImage(CSSValue*& value)
{
    Value* val = valueList->current();

    if (!val)
        return false;

    if (val->id == CSS_VAL_NONE) {
        value = new CSSImageValue();
        return true;
    }

    if (val->unit == CSSPrimitiveValue::CSS_URI) {
        String uri = parseURL(domString(val->string));
        if (!uri.isEmpty()) {
            /* TEMPORARY until SVGImage lands (phase C in
             * docs/design-ksvg2-revival.md): SVG-as-image has no raster path,
             * so the declaration would draw nothing. Rejecting it here lets an
             * earlier declaration in the same rule keep its PNG fallback -
             * netease's nav sprite declares the PNG first and the SVG second. */
            String path = uri;
            int cut = path.find('?');
            if (cut >= 0)
                path = path.left(cut);
            cut = path.find('#');
            if (cut >= 0)
                path = path.left(cut);
            if (m_rejectSvgBackground && path.lower().endsWith(".svg"))
                return false;

            /* A var()-expanded value is parsed by a parser without a style
             * element; fall back to the document base so relative URLs still
             * resolve (an empty base made the image URL empty and the image
             * never loaded — see hist-lessons R85). */
            String base;
            if (styleElement)
                base = styleElement->baseURL();
            else if (Document* doc = document())
                base = doc->baseURL();

            value = new CSSImageValue(String(KURL(base.deprecatedString(), uri.deprecatedString()).url()),
                                     styleElement);
        }
        return true;
    }

    if (val->unit == Value::QFunction && val->function) {
        String fname = domString(val->function->name).lower();

        if (fname.endsWith(String("gradient("))) {
            value = parseGradientFunction(val);
            if (!value) {
                /* CSS: an invalid value makes the declaration invalid, so an
                 * EARLIER declaration in the same rule keeps its image. Painting
                 * nothing instead silently overrode that earlier image (a
                 * `url(png)` followed by another engine's gradient lost the PNG).
                 *
                 * The one exception is Chrome's 2011 `-webkit-gradient(linear, …)`
                 * form: Chrome accepts it, we cannot rasterize it yet, so keep the
                 * old "valid but empty" behaviour - dropping the declaration would
                 * also throw away the colour of a `background: <gradient> #eee`
                 * shorthand (see docs/arch-capability-gaps.md). */
                if (fname.startsWith(String("-webkit-gradient")))
                    value = new CSSImageValue();
                else
                    return false;
            }
            return true;
        }
    }

    return false;
}

CSSValue* CSSParser::parseBackgroundPositionXY(bool& xFound, bool& yFound)
{
    int id = valueList->current()->id;
    if (id == CSS_VAL_LEFT || id == CSS_VAL_TOP || id == CSS_VAL_RIGHT || id == CSS_VAL_BOTTOM || id == CSS_VAL_CENTER) {
        int percent = 0;
        if (id == CSS_VAL_LEFT || id == CSS_VAL_RIGHT) {
            if (xFound)
                return 0;
            xFound = true;
            if (id == CSS_VAL_RIGHT)
                percent = 100;
        }
        else if (id == CSS_VAL_TOP || id == CSS_VAL_BOTTOM) {
            if (yFound)
                return 0;
            yFound = true;
            if (id == CSS_VAL_BOTTOM)
                percent = 100;
        }
        else if (id == CSS_VAL_CENTER)
            // Center is ambiguous, so we're not sure which position we've found yet, an x or a y.
            percent = 50;
        return new CSSPrimitiveValue(percent, CSSPrimitiveValue::CSS_PERCENTAGE);
    }
    if (validUnit(valueList->current(), FPercent|FLength, strict))
        return new CSSPrimitiveValue(valueList->current()->fValue,
                                         (CSSPrimitiveValue::UnitTypes)valueList->current()->unit);
                
    return 0;
}

void CSSParser::parseBackgroundPosition(CSSValue*& value1, CSSValue*& value2)
{
    value1 = value2 = 0;
    Value* value = valueList->current();
    
    // Parse the first value.  We're just making sure that it is one of the valid keywords or a percentage/length.
    bool value1IsX = false, value1IsY = false;
    value1 = parseBackgroundPositionXY(value1IsX, value1IsY);
    if (!value1)
        return;
    
    // It only takes one value for background-position to be correctly parsed if it was specified in a shorthand (since we
    // can assume that any other values belong to the rest of the shorthand).  If we're not parsing a shorthand, though, the
    // value was explicitly specified for our property.
    value = valueList->next();
    
    // First check for the comma.  If so, we are finished parsing this value or value pair.
    if (value && value->unit == Value::Operator && value->iValue == ',')
        value = 0;
    
    bool value2IsX = false, value2IsY = false;
    if (value) {
        value2 = parseBackgroundPositionXY(value2IsX, value2IsY);
        if (value2)
            valueList->next();
        else {
            if (!inShorthand()) {
                delete value1;
                value1 = 0;
                return;
            }
        }
    }
    
    if (!value2)
        // Only one value was specified.  If that value was not a keyword, then it sets the x position, and the y position
        // is simply 50%.  This is our default.
        // For keywords, the keyword was either an x-keyword (left/right), a y-keyword (top/bottom), or an ambiguous keyword (center).
        // For left/right/center, the default of 50% in the y is still correct.
        value2 = new CSSPrimitiveValue(50, CSSPrimitiveValue::CSS_PERCENTAGE);

    if (value1IsY || value2IsX) {
        // Swap our two values.
        CSSValue* val = value2;
        value2 = value1;
        value1 = val;
    }
}

CSSValue* CSSParser::parseBackgroundSize()
{
    Value* value = valueList->current();
    CSSPrimitiveValue* parsedValue1;

    /* "cover" and "contain" have no keyword ids in this build; recognise them by
     * text and encode them as the sentinel numbers -1 / -2 (a negative length is
     * never a valid background-size, so it is unambiguous). */
    if (value->id == 0 && value->unit == CSSPrimitiveValue::CSS_IDENT) {
        String text = domString(value->string);

        if (equalIgnoringCase(text, "cover"))
            return new CSSPrimitiveValue(-1, CSSPrimitiveValue::CSS_NUMBER);
        if (equalIgnoringCase(text, "contain"))
            return new CSSPrimitiveValue(-2, CSSPrimitiveValue::CSS_NUMBER);
    }

    if (value->id == CSS_VAL_AUTO)
        parsedValue1 = new CSSPrimitiveValue(0, CSSPrimitiveValue::CSS_UNKNOWN);
    else {
        if (!validUnit(value, FLength|FPercent, strict))
            return 0;
        parsedValue1 = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes)value->unit);
    }
    
    CSSPrimitiveValue* parsedValue2 = parsedValue1;
    /* The second value is optional: in a shorthand (`background: url() 0 0/16px
     * no-repeat`) the next token may belong to another property, so a
     * non-length simply means "one value" instead of failing the whole
     * declaration. */
    unsigned index = valueList->currentIndex();
    if ((value = valueList->next())) {
        if (value->id == CSS_VAL_AUTO)
            parsedValue2 = new CSSPrimitiveValue(0, CSSPrimitiveValue::CSS_UNKNOWN);
        else if (validUnit(value, FLength|FPercent, strict))
            parsedValue2 = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes)value->unit);
        else
            valueList->setCurrent(index);
    }
    
    Pair* pair = new Pair(parsedValue1, parsedValue2);
    return new CSSPrimitiveValue(pair);
}

bool CSSParser::parseBackgroundProperty(int propId, int& propId1, int& propId2, 
                                        CSSValue*& retValue1, CSSValue*& retValue2)
{
    CSSValueList *values = 0, *values2 = 0;
    Value* val;
    CSSValue *value = 0, *value2 = 0;
    bool allowComma = false;
    
    retValue1 = retValue2 = 0;
    propId1 = propId;
    propId2 = propId;
    if (propId == CSS_PROP_BACKGROUND_POSITION) {
        propId1 = CSS_PROP_BACKGROUND_POSITION_X;
        propId2 = CSS_PROP_BACKGROUND_POSITION_Y;
    }

    while ((val = valueList->current())) {
        CSSValue *currValue = 0, *currValue2 = 0;
        if (allowComma) {
            if (val->unit != Value::Operator || val->iValue != ',')
                goto failed;
            valueList->next();
            allowComma = false;
        } else {
            switch (propId) {
                case CSS_PROP_BACKGROUND_ATTACHMENT:
                    if (val->id == CSS_VAL_SCROLL || val->id == CSS_VAL_FIXED) {
                        currValue = new CSSPrimitiveValue(val->id);
                        valueList->next();
                    }
                    break;
                case CSS_PROP_BACKGROUND_COLOR:
                    currValue = parseBackgroundColor();
                    if (currValue)
                        valueList->next();
                    break;
                case CSS_PROP_BACKGROUND_IMAGE:
                    if (parseBackgroundImage(currValue))
                        valueList->next();
                    break;
                case CSS_PROP__WEBKIT_BACKGROUND_CLIP:
                case CSS_PROP__WEBKIT_BACKGROUND_ORIGIN:
                    if (val->id == CSS_VAL_BORDER || val->id == CSS_VAL_PADDING || val->id == CSS_VAL_CONTENT) {
                        currValue = new CSSPrimitiveValue(val->id);
                        valueList->next();
                    } else if (val->id == CSS_VAL_BORDER_BOX || val->id == CSS_VAL_CONTENT_BOX) {
                        /* Modern spellings; "padding-box" is not a keyword in this
                         * build, so it is recognised by its text below. */
                        currValue = new CSSPrimitiveValue(val->id);
                        valueList->next();
                    } else if (val->id == 0 && val->unit == CSSPrimitiveValue::CSS_IDENT &&
                               equalIgnoringCase(domString(val->string), "padding-box")) {
                        currValue = new CSSPrimitiveValue(CSS_VAL_PADDING);
                        valueList->next();
                    }
                    break;
                case CSS_PROP_BACKGROUND_POSITION:
                    parseBackgroundPosition(currValue, currValue2);
                    // unlike the other functions, parseBackgroundPosition advances the valueList pointer
                    break;
                case CSS_PROP_BACKGROUND_POSITION_X: {
                    bool xFound = false, yFound = true;
                    currValue = parseBackgroundPositionXY(xFound, yFound);
                    if (currValue)
                        valueList->next();
                    break;
                }
                case CSS_PROP_BACKGROUND_POSITION_Y: {
                    bool xFound = true, yFound = false;
                    currValue = parseBackgroundPositionXY(xFound, yFound);
                    if (currValue)
                        valueList->next();
                    break;
                }
                case CSS_PROP__WEBKIT_BACKGROUND_COMPOSITE:
                    if ((val->id >= CSS_VAL_CLEAR && val->id <= CSS_VAL_PLUS_LIGHTER) || val->id == CSS_VAL_HIGHLIGHT) {
                        currValue = new CSSPrimitiveValue(val->id);
                        valueList->next();
                    }
                    break;
                case CSS_PROP_BACKGROUND_REPEAT:
                    if (val->id >= CSS_VAL_REPEAT && val->id <= CSS_VAL_NO_REPEAT) {
                        currValue = new CSSPrimitiveValue(val->id);
                        valueList->next();
                    }
                    break;
                case CSS_PROP__WEBKIT_BACKGROUND_SIZE:
                    currValue = parseBackgroundSize();
                    if (currValue)
                        valueList->next();
                    break;
            }
            if (!currValue)
                goto failed;
            
            if (value && !values) {
                values = new CSSValueList();
                values->append(value);
                value = 0;
            }
            
            if (value2 && !values2) {
                values2 = new CSSValueList();
                values2->append(value2);
                value2 = 0;
            }
            
            if (values)
                values->append(currValue);
            else
                value = currValue;
            if (currValue2) {
                if (values2)
                    values2->append(currValue2);
                else
                    value2 = currValue2;
            }
            allowComma = true;
        }
        
        // When parsing the 'background' shorthand property, we let it handle building up the lists for all
        // properties.
        if (inShorthand())
            break;
    }

    if (values && values->length()) {
        retValue1 = values;
        if (values2 && values2->length())
            retValue2 = values2;
        return true;
    }
    if (value) {
        retValue1 = value;
        retValue2 = value2;
        return true;
    }

failed:
    delete values; delete values2;
    delete value; delete value2;
    return false;
}

#define DASHBOARD_REGION_NUM_PARAMETERS  6
#define DASHBOARD_REGION_SHORT_NUM_PARAMETERS  2

static Value *skipCommaInDashboardRegion (ValueList *args)
{
    if (args->size() == (DASHBOARD_REGION_NUM_PARAMETERS*2-1) ||
         args->size() == (DASHBOARD_REGION_SHORT_NUM_PARAMETERS*2-1)) {
        Value *current = args->current();
        if (current->unit == Value::Operator && current->iValue == ',')
            return args->next();
    }
    return args->current();
}

bool CSSParser::parseDashboardRegions(int propId, bool important)
{
    bool valid = true;
    
    Value *value = valueList->current();

    if (value->id == CSS_VAL_NONE) {
        if (valueList->next())
            return false;
        addProperty(propId, new CSSPrimitiveValue(value->id), important);
        return valid;
    }
        
    RefPtr<DashboardRegion> firstRegion = new DashboardRegion;
    DashboardRegion* region = 0;

    while (value) {
        if (region == 0) {
            region = firstRegion.get();
        } else {
            RefPtr<DashboardRegion> nextRegion = new DashboardRegion();
            region->m_next = nextRegion;
            region = nextRegion.get();
        }
        
        if (value->unit != Value::QFunction) {
            valid = false;
            break;
        }
            
        // Commas count as values, so allow:
        // dashboard-region(label, type, t, r, b, l) or dashboard-region(label type t r b l)
        // dashboard-region(label, type, t, r, b, l) or dashboard-region(label type t r b l)
        // also allow
        // dashboard-region(label, type) or dashboard-region(label type)
        // dashboard-region(label, type) or dashboard-region(label type)
        ValueList* args = value->function->args;
        String fname = domString(value->function->name).lower();
        if (fname != "dashboard-region(" || !args) {
            valid = false;
            break;
        }
        
        int numArgs = args->size();
        if ((numArgs != DASHBOARD_REGION_NUM_PARAMETERS && numArgs != (DASHBOARD_REGION_NUM_PARAMETERS*2-1)) &&
            (numArgs != DASHBOARD_REGION_SHORT_NUM_PARAMETERS && numArgs != (DASHBOARD_REGION_SHORT_NUM_PARAMETERS*2-1))){
            valid = false;
            break;
        }
            
        // First arg is a label.
        Value* arg = args->current();
        if (arg->unit != CSSPrimitiveValue::CSS_IDENT) {
            valid = false;
            break;
        }
            
        region->m_label = domString(arg->string);

        // Second arg is a type.
        arg = args->next();
        arg = skipCommaInDashboardRegion (args);
        if (arg->unit != CSSPrimitiveValue::CSS_IDENT) {
            valid = false;
            break;
        }

        String geometryType = domString(arg->string).lower();
        if (geometryType == "circle")
            region->m_isCircle = true;
        else if (geometryType == "rectangle")
            region->m_isRectangle = true;
        else {
            valid = false;
            break;
        }
            
        region->m_geometryType = domString(arg->string);

        if (numArgs == DASHBOARD_REGION_SHORT_NUM_PARAMETERS || numArgs == (DASHBOARD_REGION_SHORT_NUM_PARAMETERS*2-1)) {
            // This originally used CSS_VAL_INVALID by accident. It might be more logical to use something else.
            CSSPrimitiveValue *amount = new CSSPrimitiveValue(CSS_VAL_INVALID);
                
            region->setTop(amount);
            region->setRight(amount);
            region->setBottom(amount);
            region->setLeft(amount);
        }
        else {
            // Next four arguments must be offset numbers
            int i;
            for (i = 0; i < 4; i++) {
                arg = args->next();
                arg = skipCommaInDashboardRegion (args);

                valid = arg->id == CSS_VAL_AUTO || validUnit(arg, FLength, strict);
                if (!valid)
                    break;
                    
                CSSPrimitiveValue *amount = arg->id == CSS_VAL_AUTO ?
                    new CSSPrimitiveValue(CSS_VAL_AUTO) :
                    new CSSPrimitiveValue(arg->fValue, (CSSPrimitiveValue::UnitTypes) arg->unit);
                    
                if (i == 0)
                    region->setTop(amount);
                else if (i == 1)
                    region->setRight(amount);
                else if (i == 2)
                    region->setBottom(amount);
                else
                    region->setLeft(amount);
            }
        }

        if (args->next())
            return false;

        value = valueList->next();
    }

    if (valid)
        addProperty(propId, new CSSPrimitiveValue(firstRegion.release()), important);
        
    return valid;
}

PassRefPtr<CSSValue> CSSParser::parseCounterContent(ValueList* args, bool counters)
{
    unsigned numArgs = args->size();
    if (counters && numArgs != 3 && numArgs != 5)
        return 0;
    if (!counters && numArgs != 1 && numArgs != 3)
        return 0;
    
    Value* i = args->current();
    RefPtr<CSSPrimitiveValue> identifier = new CSSPrimitiveValue(domString(i->string),
        CSSPrimitiveValue::CSS_STRING);

    RefPtr<CSSPrimitiveValue> separator;
    if (!counters)
        separator = new CSSPrimitiveValue(String(), CSSPrimitiveValue::CSS_STRING);
    else {
        i = args->next();
        if (i->unit != Value::Operator || i->iValue != ',')
            return 0;
        
        i = args->next();
        if (i->unit != CSSPrimitiveValue::CSS_STRING)
            return 0;
        
        separator = new CSSPrimitiveValue(domString(i->string), (CSSPrimitiveValue::UnitTypes) i->unit);
    }

    RefPtr<CSSPrimitiveValue> listStyle;
    i = args->next();
    if (!i) // Make the list style default decimal
        listStyle = new CSSPrimitiveValue(CSS_VAL_DECIMAL - CSS_VAL_DISC, CSSPrimitiveValue::CSS_NUMBER);
    else {
        if (i->unit != Value::Operator || i->iValue != ',')
            return 0;
        
        i = args->next();
        if (i->unit != CSSPrimitiveValue::CSS_IDENT)
            return 0;
        
        short ls = 0;
        if (i->id == CSS_VAL_NONE)
            ls = CSS_VAL_KATAKANA_IROHA - CSS_VAL_DISC + 1;
        else if (i->id >= CSS_VAL_DISC && i->id <= CSS_VAL_KATAKANA_IROHA)
            ls = i->id - CSS_VAL_DISC;
        else
            return 0;

        listStyle = new CSSPrimitiveValue(ls, (CSSPrimitiveValue::UnitTypes) i->unit);
    }

    return new CSSPrimitiveValue(new Counter(identifier.release(), listStyle.release(), separator.release()));
}

bool CSSParser::parseShape(int propId, bool important)
{
    Value *value = valueList->current();
    ValueList *args = value->function->args;
    String fname = domString(value->function->name).lower();
    if (fname != "rect(" || !args)
        return false;

    // rect(t, r, b, l) || rect(t r b l)
    if (args->size() != 4 && args->size() != 7)
        return false;
    Rect *rect = new Rect();
    bool valid = true;
    int i = 0;
    Value *a = args->current();
    while (a) {
        valid = a->id == CSS_VAL_AUTO || validUnit(a, FLength, strict);
        if (!valid)
            break;
        CSSPrimitiveValue *length = a->id == CSS_VAL_AUTO ?
            new CSSPrimitiveValue(CSS_VAL_AUTO) :
            new CSSPrimitiveValue(a->fValue, (CSSPrimitiveValue::UnitTypes) a->unit);
        if (i == 0)
            rect->setTop(length);
        else if (i == 1)
            rect->setRight(length);
        else if (i == 2)
            rect->setBottom(length);
        else
            rect->setLeft(length);
        a = args->next();
        if (a && args->size() == 7) {
            if (a->unit == Value::Operator && a->iValue == ',') {
                a = args->next();
            } else {
                valid = false;
                break;
            }
        }
        i++;
    }
    if (valid) {
        addProperty(propId, new CSSPrimitiveValue(rect), important);
        valueList->next();
        return true;
    }
    delete rect;
    return false;
}

// [ 'font-style' || 'font-variant' || 'font-weight' ]? 'font-size' [ / 'line-height' ]? 'font-family'
bool CSSParser::parseFont(bool important)
{
    bool valid = true;
    Value *value = valueList->current();
    FontValue *font = new FontValue;
    // optional font-style, font-variant and font-weight
    while (value) {
        int id = value->id;
        if (id) {
            if (id == CSS_VAL_NORMAL) {
                // do nothing, it's the inital value for all three
            } else if (id == CSS_VAL_ITALIC || id == CSS_VAL_OBLIQUE) {
                if (font->style)
                    goto invalid;
                font->style = new CSSPrimitiveValue(id);
            } else if (id == CSS_VAL_SMALL_CAPS) {
                if (font->variant)
                    goto invalid;
                font->variant = new CSSPrimitiveValue(id);
            } else if (id >= CSS_VAL_BOLD && id <= CSS_VAL_LIGHTER) {
                if (font->weight)
                    goto invalid;
                font->weight = new CSSPrimitiveValue(id);
            } else {
                valid = false;
            }
        } else if (!font->weight && validUnit(value, FInteger|FNonNeg, true)) {
            int weight = (int)value->fValue;
            int val = 0;
            if (weight == 100)
                val = CSS_VAL_100;
            else if (weight == 200)
                val = CSS_VAL_200;
            else if (weight == 300)
                val = CSS_VAL_300;
            else if (weight == 400)
                val = CSS_VAL_400;
            else if (weight == 500)
                val = CSS_VAL_500;
            else if (weight == 600)
                val = CSS_VAL_600;
            else if (weight == 700)
                val = CSS_VAL_700;
            else if (weight == 800)
                val = CSS_VAL_800;
            else if (weight == 900)
                val = CSS_VAL_900;

            if (val)
                font->weight = new CSSPrimitiveValue(val);
            else
                valid = false;
        } else {
            valid = false;
        }
        if (!valid)
            break;
        value = valueList->next();
    }
    if (!value)
        goto invalid;

    // set undefined values to default
    if (!font->style)
        font->style = new CSSPrimitiveValue(CSS_VAL_NORMAL);
    if (!font->variant)
        font->variant = new CSSPrimitiveValue(CSS_VAL_NORMAL);
    if (!font->weight)
        font->weight = new CSSPrimitiveValue(CSS_VAL_NORMAL);

    // now a font size _must_ come
    // <absolute-size> | <relative-size> | <length> | <percentage> | inherit
    if (value->id >= CSS_VAL_XX_SMALL && value->id <= CSS_VAL_LARGER)
        font->size = new CSSPrimitiveValue(value->id);
    else if (validUnit(value, FLength|FPercent, strict))
        font->size = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes) value->unit);
    value = valueList->next();
    if (!font->size || !value)
        goto invalid;

    if (value->unit == Value::Operator && value->iValue == '/') {
        // line-height
        value = valueList->next();
        if (!value)
            goto invalid;
        if (value->id == CSS_VAL_NORMAL) {
            // default value, nothing to do
        } else if (validUnit(value, FNumber|FLength|FPercent, strict))
            font->lineHeight = new CSSPrimitiveValue(value->fValue, (CSSPrimitiveValue::UnitTypes) value->unit);
        else
            goto invalid;
        value = valueList->next();
        if (!value)
            goto invalid;
    }
    
    if (!font->lineHeight)
        font->lineHeight = new CSSPrimitiveValue(CSS_VAL_NORMAL);

    // font family must come now
    font->family = parseFontFamily();

    if (valueList->current() || !font->family)
        goto invalid;

    addProperty(CSS_PROP_FONT, font, important);
    return true;

 invalid:
    delete font;
    return false;
}

CSSValueList* CSSParser::parseFontFamily()
{
    CSSValueList* list = new CSSValueList;
    Value* value = valueList->current();
    FontFamilyValue* currFamily = 0;
    while (value) {
        Value* nextValue = valueList->next();
        bool nextValBreaksFont = !nextValue ||
                                 (nextValue->unit == Value::Operator && nextValue->iValue == ',');
        bool nextValIsFontName = nextValue &&
            ((nextValue->id >= CSS_VAL_SERIF && nextValue->id <= CSS_VAL__WEBKIT_BODY) ||
            (nextValue->unit == CSSPrimitiveValue::CSS_STRING || nextValue->unit == CSSPrimitiveValue::CSS_IDENT));

        if (value->id >= CSS_VAL_SERIF && value->id <= CSS_VAL__WEBKIT_BODY) {
            if (currFamily) {
                currFamily->parsedFontName += ' ';
                currFamily->parsedFontName += deprecatedString(value->string);
            }
            else if (nextValBreaksFont || !nextValIsFontName)
                list->append(new CSSPrimitiveValue(value->id));
            else
                list->append(currFamily = new FontFamilyValue(deprecatedString(value->string)));
        }
        else if (value->unit == CSSPrimitiveValue::CSS_STRING) {
            // Strings never share in a family name.
            currFamily = 0;
            list->append(new FontFamilyValue(deprecatedString(value->string)));
        }
        else if (value->unit == CSSPrimitiveValue::CSS_IDENT) {
            if (currFamily) {
                currFamily->parsedFontName += ' ';
                currFamily->parsedFontName += deprecatedString(value->string);
            }
            else if (nextValBreaksFont || !nextValIsFontName)
                list->append(new FontFamilyValue(deprecatedString(value->string)));
            else
                list->append(currFamily = new FontFamilyValue(deprecatedString(value->string)));
        }
        else {
            break;
        }
        
        if (!nextValue)
            break;

        if (nextValBreaksFont) {
            value = valueList->next();
            currFamily = 0;
        }
        else if (nextValIsFontName)
            value = nextValue;
        else
            break;
    }
    if (!list->length()) {
        delete list;
        list = 0;
    }
    return list;
}

bool CSSParser::parseFontFaceSrc()
{
    CSSValueList* values = new CSSValueList();
    Value* val;
    bool expectComma = false;
    bool allowFormat = false;
    bool failed = false;
    CSSFontFaceSrcValue* parsedValue = 0;
    CSSFontFaceSrcValue* uriValue = 0;
    while ((val = valueList->current())) {
        parsedValue = 0;
        if (val->unit == CSSPrimitiveValue::CSS_URI && !expectComma) {
            String value = parseURL(domString(val->string));
            parsedValue = new CSSFontFaceSrcValue(String(KURL(styleElement->baseURL().deprecatedString(), value.deprecatedString()).url()), false);
            uriValue = parsedValue;
            allowFormat = true;
            /* One item was consumed: a comma may follow before the next url()
             * or local(). Without this the comma below would not be consumed
             * and the whole src list (e.g. "url(a) format('truetype'),
             * url(b)") was rejected as invalid. */
            expectComma = true;
        } else if (val->unit == Value::QFunction) {
            // There are two allowed functions: local() and format().             
            String fname = domString(val->function->name).lower();
            ValueList* args = val->function->args;
            if (args && args->size() == 1) {
                if (fname == "local(" && !expectComma) {
                    // Parse it.
                    expectComma = true;
                    allowFormat = false;
                    Value* a = args->current();
                    uriValue = 0;
                    parsedValue = new CSSFontFaceSrcValue(domString(a->string), true);
                } else if (fname == "format(" && allowFormat && uriValue) {
                    allowFormat = false;
                    uriValue->setFormat(domString(args->current()->string));
                    uriValue = 0;
                    valueList->next();
                    continue;
                }
            }
        } else if (val->unit == Value::Operator && val->iValue == ',' && expectComma) {
            expectComma = false;
            allowFormat = false;
            uriValue = 0;
            valueList->next();
            continue;
        }
    
        if (parsedValue)
            values->append(parsedValue);
        else {
            failed = true;
            break;
        }
        valueList->next();
    }
    
    if (values->length() && !failed) {
        addProperty(CSS_PROP_SRC, values, important);
        valueList->next();
        return true;
    }
    
    delete values;
    return false;
}

bool CSSParser::parseColor(const String &name, RGBA32& rgb, bool strict)
{
    if (!strict && Color::parseHexColor(name, rgb))
        return true;

    // try a little harder
    Color tc;
    tc.setNamedColor(name.lower());
    if (tc.isValid()) {
        rgb = tc.rgb();
        return true;
    }

    return false;
}

/* CSS Color 4 writes the same functions space separated (`rgb(1 2 3)`,
 * `hsl(200 60% 20% / .5)`) while the 2008 grammar only knew the comma form.
 * The tokenizer hands us either an Operator(',')/Operator('/') between values
 * or the bare values back to back, so a single loop can take both. Returns the
 * number of components consumed (0 on error). */
int CSSParser::parseColorParameters(Value* value, int* colorArray)
{
    ValueList* args = value->function->args;
    Value* v;

    if (!args)
        return 0;

    v = args->current();
    int n = 0;
    while (v && n < 4) {
        if (v->unit == Value::Operator) {
            if (v->iValue != ',' && v->iValue != '/')
                return 0;
            v = args->next();
            continue;
        }

        if (n < 3) {
            if (!validUnit(v, FInteger | FPercent, true))
                return 0;
            /* Percentages are of 255 and round (Chrome: 32% of 255 = 81.6 -> 82);
             * the old 256/100 truncation gave 81. */
            int component = v->unit == CSSPrimitiveValue::CSS_PERCENTAGE
                                ? static_cast<int>(v->fValue * 255.0 / 100.0 + 0.5)
                                : static_cast<int>(v->fValue);
            colorArray[n] = min(255, max(0, component));
        } else {
            if (!validUnit(v, FNumber | FPercent, true))
                return 0;
            double alpha = v->unit == CSSPrimitiveValue::CSS_PERCENTAGE ? v->fValue / 100.0 : v->fValue;
            /* Round, do not truncate: `50%` must land on 0x80 (0.502), not 0x7F. */
            colorArray[3] = static_cast<int>(max(0.0, min(1.0, alpha)) * 255.0 + 0.5);
        }
        ++n;
        v = args->next();
    }
    return n;
}

// CSS3 sepcification defines the format of a HSL color as
// hsl(<number>, <percent>, <percent>)
// and with alpha, the format is
// hsla(<number>, <percent>, <percent>, <number>)
// The first value, HUE, is in an angle with a value between 0 and 360
// CSS Color 4 also allows `hsl(200 60% 20%)` and `hsl(200 60% 20% / .5)`,
// plus `deg`/`turn`-style hues.
int CSSParser::parseHSLParameters(Value* value, double* colorArray)
{
    ValueList* args = value->function->args;
    Value* v;

    if (!args)
        return 0;

    v = args->current();
    int n = 0;
    while (v && n < 4) {
        if (v->unit == Value::Operator) {
            if (v->iValue != ',' && v->iValue != '/')
                return 0;
            v = args->next();
            continue;
        }

        if (n == 0) {
            if (!validUnit(v, FNumber | FAngle, true))
                return 0;
            // normalize the Hue value and change it to be between 0 and 1.0
            double hue = v->fValue;
            /* CSS_DEG already is degrees; only the other angle units convert. */
            if (v->unit == CSSPrimitiveValue::CSS_RAD)
                hue = hue * 180.0 / M_PI;
            else if (v->unit == CSSPrimitiveValue::CSS_GRAD)
                hue = hue * 0.9;
            colorArray[0] = (((static_cast<int>(hue) % 360) + 360) % 360) / 360.0;
        } else if (n < 3) {
            if (!validUnit(v, FPercent | FNumber, true))
                return 0;
            double percent = v->unit == CSSPrimitiveValue::CSS_PERCENTAGE ? v->fValue : v->fValue * 100.0;
            colorArray[n] = max(0.0, min(100.0, percent)) / 100.0; // needs to be value between 0 and 1.0
        } else {
            if (!validUnit(v, FNumber | FPercent, true))
                return 0;
            double alpha = v->unit == CSSPrimitiveValue::CSS_PERCENTAGE ? v->fValue / 100.0 : v->fValue;
            colorArray[3] = max(0.0, min(1.0, alpha));
        }
        ++n;
        v = args->next();
    }
    return n;
}

CSSPrimitiveValue *CSSParser::parseColor(Value* value)
{
    RGBA32 c = Color::transparent;
    if (!parseColorFromValue(value ? value : valueList->current(), c))
        return 0;
    return new CSSPrimitiveValue(c);
}

bool CSSParser::parseColorFromValue(Value* value, RGBA32& c, bool svg)
{
    if (!strict && value->unit == CSSPrimitiveValue::CSS_NUMBER &&
        value->fValue >= 0. && value->fValue < 1000000.) {
        String str = String::format("%06d", (int)(value->fValue+.5));
        if (!CSSParser::parseColor(str, c, strict))
            return false;
    } else if (value->unit == CSSPrimitiveValue::CSS_RGBCOLOR ||
                value->unit == CSSPrimitiveValue::CSS_IDENT ||
                (!strict && value->unit == CSSPrimitiveValue::CSS_DIMENSION)) {
        if (!CSSParser::parseColor(domString(value->string), c, strict && value->unit == CSSPrimitiveValue::CSS_IDENT))
            return false;
    } else if (!svg && value->unit == Value::QFunction && value->function->args) {
        String function = domString(value->function->name).lower();

        if (function == "rgb(" || function == "rgba(") {
            int colorValues[4] = { 0, 0, 0, 255 };
            int components = parseColorParameters(value, colorValues);
            if (components < 3)
                return false;
            c = components == 4 ? makeRGBA(colorValues[0], colorValues[1], colorValues[2], colorValues[3])
                                : makeRGB(colorValues[0], colorValues[1], colorValues[2]);
        } else if (function == "hsl(" || function == "hsla(") {
            double colorValues[4] = { 0, 0, 0, 1.0 };
            int components = parseHSLParameters(value, colorValues);
            if (components < 3)
                return false;
            c = makeRGBAFromHSLA(colorValues[0], colorValues[1], colorValues[2],
                                 components == 4 ? colorValues[3] : 1.0);
        } else
            return false;
    } else
        return false;

    return true;
}

// This class tracks parsing state for shadow values.  If it goes out of scope (e.g., due to an early return)
// without the allowBreak bit being set, then it will clean up all of the objects and destroy them.
struct ShadowParseContext {
    ShadowParseContext()
    :values(0), x(0), y(0), blur(0), spread(0), color(0),
     allowX(true), allowY(false), allowBlur(false), allowSpread(false), allowColor(true),
     allowBreak(true)
    {}

    bool allowLength() { return allowX || allowY || allowBlur || allowSpread; }

    void commitValue() {
        // Handle the ,, case gracefully by doing nothing.
        if (x || y || blur || spread || color) {
            if (!values)
                values = new CSSValueList();
            
            // Construct the current shadow value and add it to the list.
            values->append(new ShadowValue(x.release(), y.release(), blur.release(), spread.release(), color.release()));
        }
        
        // Now reset for the next shadow value.
        x = y = blur = spread = color = 0;
        allowX = allowColor = allowBreak = true;
        allowY = allowBlur = allowSpread = false;
    }

    void commitLength(Value* v) {
        RefPtr<CSSPrimitiveValue> val = new CSSPrimitiveValue(v->fValue, (CSSPrimitiveValue::UnitTypes)v->unit);

        if (allowX) {
            x = val.release();
            allowX = false; allowY = true; allowColor = false; allowBreak = false;
        }
        else if (allowY) {
            y = val.release();
            allowY = false; allowBlur = true; allowColor = true; allowBreak = true;
        }
        else if (allowBlur) {
            blur = val.release();
            allowBlur = false; allowSpread = true;
        }
        else if (allowSpread) {
            spread = val.release();
            allowSpread = false;
        }
    }

    void commitColor(CSSPrimitiveValue* val) {
        color = val;
        allowColor = false;
        if (allowX)
            allowBreak = false;
        else
            allowBlur = allowSpread = false;
    }
    
    RefPtr<CSSValueList> values;
    RefPtr<CSSPrimitiveValue> x;
    RefPtr<CSSPrimitiveValue> y;
    RefPtr<CSSPrimitiveValue> blur;
    RefPtr<CSSPrimitiveValue> spread;
    RefPtr<CSSPrimitiveValue> color;

    bool allowX;
    bool allowY;
    bool allowBlur;
    bool allowSpread;
    bool allowColor;
    bool allowBreak;
};

bool CSSParser::parseShadow(int propId, bool important)
{
    ShadowParseContext context;
    Value* val;
    while ((val = valueList->current())) {
        // Check for a comma break first.
        if (val->unit == Value::Operator) {
            if (val->iValue != ',' || !context.allowBreak)
                // Other operators aren't legal or we aren't done with the current shadow
                // value.  Treat as invalid.
                return false;
            
            // The value is good.  Commit it.
            context.commitValue();
        }
        // Check to see if we're a length.
        else if (validUnit(val, FLength, true)) {
            // We required a length and didn't get one. Invalid.
            if (!context.allowLength())
                return false;

            // A length is allowed here.  Construct the value and add it.
            context.commitLength(val);
        }
        else {
            // The only other type of value that's ok is a color value.
            CSSPrimitiveValue* parsedColor = 0;
            bool isColor = (val->id >= CSS_VAL_AQUA && val->id <= CSS_VAL_WINDOWTEXT || val->id == CSS_VAL_MENU ||
                            (val->id >= CSS_VAL__WEBKIT_FOCUS_RING_COLOR && val->id <= CSS_VAL__WEBKIT_TEXT && !strict));
            if (isColor) {
                if (!context.allowColor)
                    return false;
                parsedColor = new CSSPrimitiveValue(val->id);
            }

            if (!parsedColor)
                // It's not built-in. Try to parse it as a color.
                parsedColor = parseColor(val);

            if (!parsedColor || !context.allowColor)
                return false; // This value is not a color or length and is invalid or
                              // it is a color, but a color isn't allowed at this point.
            
            context.commitColor(parsedColor);
        }
        
        valueList->next();
    }

    if (context.allowBreak) {
        context.commitValue();
        if (context.values->length()) {
            addProperty(propId, context.values.release(), important);
            valueList->next();
            return true;
        }
    }
    
    return false;
}

struct BorderImageParseContext
{
    BorderImageParseContext()
    :m_allowBreak(false), m_allowNumber(false), m_allowSlash(false), m_allowWidth(false),
     m_allowRule(false), m_image(0), m_top(0), m_right(0), m_bottom(0), m_left(0), m_borderTop(0), m_borderRight(0), m_borderBottom(0),
     m_borderLeft(0), m_horizontalRule(0), m_verticalRule(0)
    {}
    
    bool allowBreak() const { return m_allowBreak; }
    bool allowNumber() const { return m_allowNumber; }
    bool allowSlash() const { return m_allowSlash; }
    bool allowWidth() const { return m_allowWidth; }
    bool allowRule() const { return m_allowRule; }

    void commitImage(CSSImageValue* image) { m_image = image; m_allowNumber = true; }
    void commitNumber(Value* v) {
        CSSPrimitiveValue* val = new CSSPrimitiveValue(v->fValue,
                                                               (CSSPrimitiveValue::UnitTypes)v->unit);
        if (!m_top)
            m_top = val;
        else if (!m_right)
            m_right = val;
        else if (!m_bottom)
            m_bottom = val;
        else {
            ASSERT(!m_left);
            m_left = val;
        }
        
        m_allowBreak = m_allowSlash = m_allowRule = true;
        m_allowNumber = !m_left;
    }
    void commitSlash() { m_allowBreak = m_allowSlash = m_allowNumber = false; m_allowWidth = true; }
    void commitWidth(Value* val) {
        if (!m_borderTop)
            m_borderTop.set(new Value(*val));
        else if (!m_borderRight)
            m_borderRight.set(new Value(*val));
        else if (!m_borderBottom)
            m_borderBottom.set(new Value(*val));
        else {
            ASSERT(!m_borderLeft);
            m_borderLeft.set(new Value(*val));
        }

        m_allowBreak = m_allowRule = true;
        m_allowWidth = !m_borderLeft;
    }
    void commitRule(int keyword) {
        if (!m_horizontalRule)
            m_horizontalRule = keyword;
        else if (!m_verticalRule)
            m_verticalRule = keyword;
        m_allowRule = !m_verticalRule;
    }
    void commitBorderImage(CSSParser* p, int propId, bool important) {
        // We need to clone and repeat values for any omissions.
        if (!m_right) {
            m_right = new CSSPrimitiveValue(m_top->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_top->primitiveType());
            m_bottom = new CSSPrimitiveValue(m_top->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_top->primitiveType());
            m_left = new CSSPrimitiveValue(m_top->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_top->primitiveType());
        }
        if (!m_bottom) {
            m_bottom = new CSSPrimitiveValue(m_top->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_top->primitiveType());
            m_left = new CSSPrimitiveValue(m_right->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_right->primitiveType());
        }
        if (!m_left)
             m_left = new CSSPrimitiveValue(m_top->getDoubleValue(), (CSSPrimitiveValue::UnitTypes)m_top->primitiveType());
             
        // Now build a rect value to hold all four of our primitive values.
        Rect* rect = new Rect;
        rect->setTop(m_top); rect->setRight(m_right); rect->setBottom(m_bottom); rect->setLeft(m_left);

        // Fill in STRETCH as the default if it wasn't specified.
        if (!m_horizontalRule)
            m_horizontalRule = CSS_VAL_STRETCH;
            
        // The vertical rule should match the horizontal rule if unspecified.
        if (!m_verticalRule)
            m_verticalRule = m_horizontalRule;

        // Make our new border image value now and add it as the result.
        CSSBorderImageValue* borderImage = new CSSBorderImageValue(m_image, rect, m_horizontalRule, m_verticalRule);
        p->addProperty(propId, borderImage, important);
            
        // Now we have to deal with the border widths.  The best way to deal with these is to actually put these values into a value
        // list and then make our parsing machinery do the parsing.
        if (m_borderTop) {
            ValueList newList;
            newList.addValue(*m_borderTop);
            if (m_borderRight)
                newList.addValue(*m_borderRight);
            if (m_borderBottom)
                newList.addValue(*m_borderBottom);
            if (m_borderLeft)
                newList.addValue(*m_borderLeft);
            p->valueList = &newList;
            p->parseValue(CSS_PROP_BORDER_WIDTH, important);
            p->valueList = 0;
        }
    }
    
    bool m_allowBreak;
    bool m_allowNumber;
    bool m_allowSlash;
    bool m_allowWidth;
    bool m_allowRule;
    
    RefPtr<CSSImageValue> m_image;
    
    RefPtr<CSSPrimitiveValue> m_top;
    RefPtr<CSSPrimitiveValue> m_right;
    RefPtr<CSSPrimitiveValue> m_bottom;
    RefPtr<CSSPrimitiveValue> m_left;
    
    OwnPtr<Value> m_borderTop;
    OwnPtr<Value> m_borderRight;
    OwnPtr<Value> m_borderBottom;
    OwnPtr<Value> m_borderLeft;
    
    int m_horizontalRule;
    int m_verticalRule;
};

bool CSSParser::parseBorderImage(int propId, bool important)
{
    // Look for an image initially.  If the first value is not a URI, then we're done.
    BorderImageParseContext context;
    Value* val = valueList->current();
    if (val->unit != CSSPrimitiveValue::CSS_URI)
        return false;
        
    String uri = parseURL(domString(val->string));
    if (uri.isEmpty())
        return false;
    
    context.commitImage(new CSSImageValue(String(KURL(styleElement->baseURL().deprecatedString(), uri.deprecatedString()).url()),
                                                             styleElement));
    while ((val = valueList->next())) {
        if (context.allowNumber() && validUnit(val, FInteger|FNonNeg|FPercent, true)) {
            context.commitNumber(val);
        } else if (context.allowSlash() && val->unit == Value::Operator && val->iValue == '/') {
            context.commitSlash();
        } else if (context.allowWidth() &&
            (val->id == CSS_VAL_THIN || val->id == CSS_VAL_MEDIUM || val->id == CSS_VAL_THICK || validUnit(val, FLength, strict))) {
            context.commitWidth(val);
        } else if (context.allowRule() &&
            (val->id == CSS_VAL_STRETCH || val->id == CSS_VAL_ROUND || val->id == CSS_VAL_REPEAT)) {
            context.commitRule(val->id);
        } else {
            // Something invalid was encountered.
            return false;
        }
    }
    
    if (context.allowBreak()) {
        // Need to fully commit as a single value.
        context.commitBorderImage(this, propId, important);
        return true;
    }
    
    return false;
}

bool CSSParser::parseCounter(int propId, int defaultValue, bool important)
{
    enum { ID, VAL } state = ID;

    RefPtr<CSSValueList> list = new CSSValueList;
    RefPtr<CSSPrimitiveValue> counterName;
    
    while (true) {
        Value* val = valueList->current();
        switch (state) {
            case ID:
                if (val && val->unit == CSSPrimitiveValue::CSS_IDENT) {
                    counterName = new CSSPrimitiveValue(domString(val->string), CSSPrimitiveValue::CSS_STRING);
                    state = VAL;
                    valueList->next();
                    continue;
                }
                break;
            case VAL: {
                int i = defaultValue;
                if (val && val->unit == CSSPrimitiveValue::CSS_NUMBER) {
                    i = (int)val->fValue;
                    valueList->next();
                }

                list->append(new CSSPrimitiveValue(new Pair(counterName.release(),
                    new CSSPrimitiveValue(i, CSSPrimitiveValue::CSS_NUMBER))));
                state = ID;
                continue;
            }
        }
        break;
    }
    
    if (list->length() > 0) {
        addProperty(propId, list.release(), important);
        return true;
    }

    return false;
}

class TransformOperationInfo
{
public:
    TransformOperationInfo(const String& fname)
    : m_type(CSSTransformValue::UnknownTransformOperation)
    , m_argCount(1)
    , m_allowSingleArgument(false)
    , m_unit(CSSParser::FUnknown)
    {
        if (fname == "scale(" || fname == "scalex(" || fname == "scaley(") {
            m_unit = CSSParser::FNumber;
            if (fname == "scale(")
                m_type = CSSTransformValue::ScaleTransformOperation;
            else if (fname == "scalex(")
                m_type = CSSTransformValue::ScaleXTransformOperation;
            else
                m_type = CSSTransformValue::ScaleYTransformOperation;
        } else if (fname == "rotate(") {
            m_type = CSSTransformValue::RotateTransformOperation;
            m_unit = CSSParser::FAngle;
        } else if (fname == "skew(" || fname == "skewx(" || fname == "skewy(") {
            m_unit = CSSParser::FAngle;
            if (fname == "skew(")
                m_type = CSSTransformValue::SkewTransformOperation;
            else if (fname == "skewx(")
                m_type = CSSTransformValue::SkewXTransformOperation;
            else
                m_type = CSSTransformValue::SkewYTransformOperation;
        } else if (fname == "translate(" || fname == "translatex(" || fname == "translatey(") {
            m_unit = CSSParser::FLength | CSSParser::FPercent;
            if (fname == "translate(")
                m_type = CSSTransformValue::TranslateTransformOperation;
            else if (fname == "translatex(")
                m_type = CSSTransformValue::TranslateXTransformOperation;
            else
                m_type = CSSTransformValue::TranslateYTransformOperation;
        } else if (fname == "matrix(") {
            m_type = CSSTransformValue::MatrixTransformOperation;
            m_argCount = 11;
            m_unit = CSSParser::FNumber;
        }
        
        if (fname == "scale(" || fname == "skew(" || fname == "translate(") {
            m_allowSingleArgument = true;
            m_argCount = 3;
        }
    }
    
    CSSTransformValue::TransformOperationType type() const { return m_type; }
    unsigned argCount() const { return m_argCount; }
    CSSParser::Units unit() const { return m_unit; }

    bool unknown() const { return m_type == CSSTransformValue::UnknownTransformOperation; }
    bool hasCorrectArgCount(unsigned argCount) { return m_argCount == argCount || (m_allowSingleArgument && argCount == 1); }

private:
    CSSTransformValue::TransformOperationType m_type;
    unsigned m_argCount;
    bool m_allowSingleArgument;
    CSSParser::Units m_unit;
};

PassRefPtr<CSSValue> CSSParser::parseTransform()
{
    if (!valueList)
        return 0;

    // The transform is a list of functional primitives that specify transform operations.  We collect a list
    // of CSSTransformValues, where each value specifies a single operation.
    RefPtr<CSSValueList> list = new CSSValueList;
    for (Value* value = valueList->current(); value; value = valueList->next()) {
        if (value->unit != Value::QFunction || !value->function)
            return 0;
        String fname = domString(value->function->name).lower();
        
        // Every primitive requires at least one argument.
        ValueList* args = value->function->args;
        if (!args)
            return 0;
        
        // See if the specified primitive is one we understand.
        TransformOperationInfo info(fname);
        if (info.unknown())
            return 0;
       
        if (!info.hasCorrectArgCount(args->size()))
            return 0;

        // Create the new CSSTransformValue for this operation and add it to our list.
        CSSTransformValue* transformValue = new CSSTransformValue(info.type());
        list->append(transformValue);

        // Snag our values.
        Value* a = args->current();
        while (a) {
            if (!validUnit(a, info.unit(), true)) // Always parse strictly, since this is a newer property, so there's no reason to be lax.
                return 0;
            
            // Add the value to the current transform operation.
            transformValue->addValue(new CSSPrimitiveValue(a->fValue, (CSSPrimitiveValue::UnitTypes) a->unit));

            a = args->next();
            if (!a)
                break;
            if (a->unit != Value::Operator || a->iValue != ',')
                return 0;
            a = args->next();
        }
    }
    
    return list.release();
}

bool CSSParser::parseTransformOrigin(int propId, int& propId1, int& propId2, CSSValue*& value, CSSValue*& value2)
{
    propId1 = propId;
    propId2 = propId;
    if (propId == CSS_PROP__WEBKIT_TRANSFORM_ORIGIN) {
        propId1 = CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_X;
        propId2 = CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_Y;
    }

    switch (propId) {
        case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN:
            parseBackgroundPosition(value, value2);
            // Unlike the other functions, parseBackgroundPosition advances the valueList pointer
            break;
        case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_X: {
            bool xFound = false, yFound = true;
            value = parseBackgroundPositionXY(xFound, yFound);
            if (value)
                valueList->next();
            break;
        }
        case CSS_PROP__WEBKIT_TRANSFORM_ORIGIN_Y: {
            bool xFound = true, yFound = false;
            value = parseBackgroundPositionXY(xFound, yFound);
            if (value)
                valueList->next();
            break;
        }
    }
    
    return value?true:false;
}

#ifdef CSS_DEBUG

static inline int yyerror(const char *str)
{
    kdDebug(6080) << "CSS parse error " << str << endl;
    return 1;
}

#else



#endif

#define END_TOKEN 0

#include "CSSGrammar.h"

int CSSParser::lex(void* yylvalWithoutType)
{
    YYSTYPE* yylval = static_cast<YYSTYPE*>(yylvalWithoutType);
    int token = lex();
    int length;
    UChar* t = text(&length);

    switch(token) {
    case WHITESPACE:
    case SGML_CD:
    case INCLUDES:
    case DASHMATCH:
        break;

    case URI:
    case STRING:
    case IDENT:
    case HEX:
    case IDSEL:
    case DIMEN:
    case UNICODERANGE:
    case FUNCTION:
    case NOTFUNCTION:
        yylval->string.characters = t;
        yylval->string.length = length;
        break;

    case IMPORT_SYM:
    case PAGE_SYM:
    case MEDIA_SYM:
    case FONT_FACE_SYM:
    case CHARSET_SYM:
    case NAMESPACE_SYM:

    case IMPORTANT_SYM:
        break;

    case QEMS:
        length--;
    case GRADS:
        length--;
    case DEGS:
    case RADS:
    case KHERZ:
        length--;
    case MSECS:
    case HERZ:
    case EMS:
    case EXS:
    case PXS:
    case CMS:
    case MMS:
    case INS:
    case PTS:
    case PCS:
        length--;
    case SECS:
    case PERCENTAGE:
        length--;
    case FLOATTOKEN:
    case INTEGER:
        yylval->val = DeprecatedString((DeprecatedChar*)t, length).toFloat();
        break;

    default:
        break;
    }

    return token;
}

static inline int toHex(char c)
{
    if ('0' <= c && c <= '9')
        return c - '0';
    if ('a' <= c && c <= 'f')
        return c - 'a' + 10;
    if ('A' <= c && c<= 'F')
        return c - 'A' + 10;
    return 0;
}

UChar* CSSParser::text(int *length)
{
    UChar* start = yytext;
    int l = yyleng;
    switch(yyTok) {
    case STRING:
        l--;
        /* nobreak */
    case HEX:
    case IDSEL:
        start++;
        l--;
        break;
    case URI:
        // "url("{w}{string}{w}")"
        // "url("{w}{url}{w}")"

        // strip "url(" and ")"
        start += 4;
        l -= 5;
        // strip {w}
        while (l &&
                (*start == ' ' || *start == '\t' || *start == '\r' ||
                 *start == '\n' || *start == '\f')) {
            start++; l--;
        }
        if (*start == '"' || *start == '\'') {
            start++; l--;
        }
        while (l &&
                (start[l-1] == ' ' || start[l-1] == '\t' || start[l-1] == '\r' ||
                 start[l-1] == '\n' || start[l-1] == '\f')) {
            l--;
        }
        if (l && (start[l-1] == '\"' || start[l-1] == '\''))
             l--;

    default:
        break;
    }

    // process escapes
    UChar* out = start;
    UChar* escape = 0;

    for (int i = 0; i < l; i++) {
        UChar* current = start + i;
        if (escape == current - 1) {
            if ((*current >= '0' && *current <= '9') ||
                 (*current >= 'a' && *current <= 'f') ||
                 (*current >= 'A' && *current <= 'F'))
                continue;
            if (yyTok == STRING &&
                 (*current == '\n' || *current == '\r' || *current == '\f')) {
                // ### handle \r\n case
                if (*current != '\r')
                    escape = 0;
                continue;
            }
            // in all other cases copy the char to output
            // ###
            *out++ = *current;
            escape = 0;
            continue;
        }
        if (escape == current - 2 && yyTok == STRING &&
             *(current-1) == '\r' && *current == '\n') {
            escape = 0;
            continue;
        }
        if (escape > current - 7 &&
             ((*current >= '0' && *current <= '9') ||
               (*current >= 'a' && *current <= 'f') ||
               (*current >= 'A' && *current <= 'F')))
            continue;
        if (escape) {
            // add escaped char
            unsigned uc = 0;
            escape++;
            while (escape < current) {
                uc *= 16;
                uc += toHex((char)(*escape));
                escape++;
            }
            // can't handle chars outside ucs2
            if (uc > 0xffff)
                uc = 0xfffd;
            *out++ = uc;
            escape = 0;
            if (*current == ' ' ||
                 *current == '\t' ||
                 *current == '\r' ||
                 *current == '\n' ||
                 *current == '\f')
                continue;
        }
        if (!escape && *current == '\\') {
            escape = current;
            continue;
        }
        *out++ = *current;
    }
    if (escape) {
        // add escaped char
        unsigned uc = 0;
        escape++;
        while (escape < start+l) {
            uc *= 16;
            uc += toHex((char)(*escape));
            escape++;
        }
        // can't handle chars outside ucs2
        if (uc > 0xffff)
            uc = 0xfffd;
        *out++ = uc;
    }
    
    *length = out - start;
    return start;
}

CSSSelector* CSSParser::createFloatingSelector()
{
    CSSSelector* selector = new CSSSelector;
    m_floatingSelectors->add(selector);
    return selector;
}

CSSSelector* CSSParser::sinkFloatingSelector(CSSSelector* selector)
{
    if (selector) {
        ASSERT(m_floatingSelectors->contains(selector));
        m_floatingSelectors->remove(selector);
    }
    return selector;
}

ValueList* CSSParser::createFloatingValueList()
{
    ValueList* list = new ValueList;
    m_floatingValueLists->add(list);
    return list;
}

ValueList* CSSParser::sinkFloatingValueList(ValueList* list)
{
    if (list) {
        ASSERT(m_floatingValueLists->contains(list));
        m_floatingValueLists->remove(list);
    }
    return list;
}

Function* CSSParser::createFloatingFunction()
{
    Function* function = new Function;
    m_floatingFunctions->add(function);
    return function;
}

Function* CSSParser::sinkFloatingFunction(Function* function)
{
    if (function) {
        ASSERT(m_floatingFunctions->contains(function));
        m_floatingFunctions->remove(function);
    }
    return function;
}

Value& CSSParser::sinkFloatingValue(Value& value)
{
    if (value.unit == Value::QFunction) {
        ASSERT(m_floatingFunctions->contains(value.function));
        m_floatingFunctions->remove(value.function);
    }
    return value;
}

MediaQueryExp* CSSParser::createFloatingMediaQueryExp(const AtomicString& mediaFeature, ValueList* values)
{
    delete m_floatingMediaQueryExp;
    m_floatingMediaQueryExp = new MediaQueryExp(mediaFeature, values);
    return m_floatingMediaQueryExp;
}

MediaQueryExp* CSSParser::sinkFloatingMediaQueryExp(MediaQueryExp* e)
{
    ASSERT(e == m_floatingMediaQueryExp);
    m_floatingMediaQueryExp = 0;
    return e;
}

Vector<MediaQueryExp*>* CSSParser::createFloatingMediaQueryExpList()
{
    if (m_floatingMediaQueryExpList) {
        deleteAllValues(*m_floatingMediaQueryExpList);
        delete m_floatingMediaQueryExpList;
    }
    m_floatingMediaQueryExpList = new Vector<MediaQueryExp*>;
    return m_floatingMediaQueryExpList;
}

Vector<MediaQueryExp*>* CSSParser::sinkFloatingMediaQueryExpList(Vector<MediaQueryExp*>* l)
{
    ASSERT(l == m_floatingMediaQueryExpList);
    m_floatingMediaQueryExpList = 0;
    return l;
}

MediaQuery* CSSParser::createFloatingMediaQuery(MediaQuery::Restrictor r, const String& mediaType, Vector<MediaQueryExp*>* exprs)
{
    delete m_floatingMediaQuery;
    m_floatingMediaQuery = new MediaQuery(r, mediaType, exprs);
    return m_floatingMediaQuery;
}

MediaQuery* CSSParser::sinkFloatingMediaQuery(MediaQuery* mq)
{
    ASSERT(mq == m_floatingMediaQuery);
    m_floatingMediaQuery = 0;
    return mq;
}

MediaList* CSSParser::createMediaList()
{
    MediaList* list = new MediaList;
    m_parsedStyleObjects.append(list);
    return list;
}

CSSRule* CSSParser::createCharsetRule(const ParseString& charset)
{
    if (!styleElement)
        return 0;
    if (!styleElement->isCSSStyleSheet())
        return 0;
    CSSCharsetRule* rule = new CSSCharsetRule(styleElement, domString(charset));
    m_parsedStyleObjects.append(rule);
    return rule;
}

CSSRule* CSSParser::createImportRule(const ParseString& URL, MediaList* media)
{
    if (!media)
        return 0;
    if (!styleElement)
        return 0;
    if (!styleElement->isCSSStyleSheet())
        return 0;
    CSSImportRule* rule = new CSSImportRule(styleElement, domString(URL), media);
    m_parsedStyleObjects.append(rule);
    return rule;
}

CSSRule* CSSParser::createMediaRule(MediaList* media, CSSRuleList* rules)
{
    if (!media)
        return 0;
    if (!rules)
        return 0;
    if (!styleElement)
        return 0;
    if (!styleElement->isCSSStyleSheet())
        return 0;
    CSSMediaRule* rule = new CSSMediaRule(styleElement, media, rules);
    m_parsedStyleObjects.append(rule);
    return rule;
}

CSSRuleList* CSSParser::createRuleList()
{
    CSSRuleList* list = new CSSRuleList;
    m_parsedRuleLists.append(list);
    return list;
}

CSSRule* CSSParser::createStyleRule(CSSSelector* selector)
{
    CSSStyleRule* rule = 0;
    if (selector) {
        rule = new CSSStyleRule(styleElement);
        m_parsedStyleObjects.append(rule);
        rule->setSelector(sinkFloatingSelector(selector));
        rule->setDeclaration(new CSSMutableStyleDeclaration(rule, parsedProperties, numParsedProperties));
    }
    clearProperties();
    return rule;
}

CSSRule* CSSParser::createFontFaceRule()
{
    CSSFontFaceRule* rule = new CSSFontFaceRule(styleElement);
    m_parsedStyleObjects.append(rule);
    rule->setDeclaration(new CSSMutableStyleDeclaration(rule, parsedProperties, numParsedProperties));
    clearProperties();
    return rule;
}

DeprecatedString deprecatedString(const ParseString& ps)
{
    return DeprecatedString(reinterpret_cast<const DeprecatedChar*>(ps.characters), ps.length);
}

#define YY_DECL int CSSParser::lex()
#define yyconst const
typedef int yy_state_type;
typedef unsigned YY_CHAR;
// this line makes sure we treat all Unicode chars correctly.
#define YY_SC_TO_UI(c) (c > 0xff ? 0xff : c)
#define YY_DO_BEFORE_ACTION \
        yytext = yy_bp; \
        yyleng = (int) (yy_cp - yy_bp); \
        yy_hold_char = *yy_cp; \
        *yy_cp = 0; \
        yy_c_buf_p = yy_cp;
#define YY_BREAK break;
#define ECHO
#define YY_RULE_SETUP
#define INITIAL 0
#define YY_STATE_EOF(state) (YY_END_OF_BUFFER + state + 1)
#define yyterminate() yyTok = END_TOKEN; return yyTok
#define YY_FATAL_ERROR(a)
// The line below is needed to build the tokenizer with conditon stack.
// The macro is used in the tokenizer grammar with lines containing
// BEGIN(mediaqueries) and BEGIN(initial). yy_start acts as index to
// tokenizer transition table, and 'mediaqueries' and 'initial' are
// offset multipliers that specify which transitions are active
// in the tokenizer during in each condition (tokenizer state)
#define BEGIN yy_start = 1 + 2 *

#include "tokenizer.cpp"

}

