/*
 * Copyright (C) 1999-2003 Lars Knoll (knoll@kde.org)
 *               1999 Waldo Bastian (bastian@kde.org)
 *               2001 Andreas Schlapbach (schlpbch@iam.unibe.ch)
 *               2001-2003 Dirk Mueller (mueller@kde.org)
 * Copyright (C) 2002, 2006, 2007 Apple Inc. All rights reserved.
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
#include "CSSSelector.h"

#include <stdlib.h>
#include <string>

namespace WebCore {

void CSSSelector::print()
{
    if (m_tagHistory)
        m_tagHistory->print();
}

unsigned int CSSSelector::specificity()
{
    // FIXME: Pseudo-elements and pseudo-classes do not have the same specificity. This function
    // isn't quite correct.
    int s = (m_tag.localName() == starAtom ? 0 : 1);
    switch (m_match) {
        case Id:
            s += 0x10000;
            break;
        case Exact:
        case Class:
        case Set:
        case List:
        case Hyphen:
        case PseudoClass:
        case PseudoElement:
        case Contain:
        case Begin:
        case End:
            s += 0x100;
        case None:
            break;
    }

    if (m_tagHistory)
        s += m_tagHistory->specificity();

    // make sure it doesn't overflow
    return s & 0xffffff;
}

/* ---- structural pseudo-classes (Selectors 3) ---------------------------
 *
 * The 2008 grammar has no production for a numeric pseudo-class argument, so
 * CSSParser::rewriteNthSelectors() rewrites `:nth-child(an+b)` into the ident
 * `:-agb-nth-c-<hex an+b>` (likewise -t / -lc / -lt) and
 * `:only-child`/`:only-of-type` into `:-agb-only-child`/`:-agb-only-of-type`.
 * Here the hex is decoded back into (a, b) so the matcher can compare sibling
 * positions. */
static int nthHexValue(UChar c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* an+b / odd / even, after whitespace is removed and lower-cased. */
static bool parseNthExpression(const char* text, int& a, int& b)
{
    std::string s;

    for (const char* p = text; *p; ++p) {
        char c = *p;

        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            continue;
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        s += c;
    }

    if (s == "odd")  { a = 2; b = 1; return true; }
    if (s == "even") { a = 2; b = 0; return true; }

    size_t nPos = s.find('n');

    if (nPos == std::string::npos) {
        char* end = 0;
        long value = strtol(s.c_str(), &end, 10);

        if (!end || *end || end == s.c_str())
            return false;
        a = 0;
        b = (int)value;
        return true;
    }

    std::string aPart = s.substr(0, nPos);
    std::string bPart = s.substr(nPos + 1);
    int aValue;

    if (aPart.empty() || aPart == "+") {
        aValue = 1;
    } else if (aPart == "-") {
        aValue = -1;
    } else {
        char* end = 0;
        long value = strtol(aPart.c_str(), &end, 10);

        if (!end || *end || end == aPart.c_str())
            return false;
        aValue = (int)value;
    }

    int bValue = 0;

    if (!bPart.empty()) {
        char* end = 0;
        long value = strtol(bPart.c_str(), &end, 10);

        if (!end || *end || end == bPart.c_str())
            return false;
        bValue = (int)value;
    }

    a = aValue;
    b = bValue;
    return true;
}

static bool decodeNthArgument(const String& value, unsigned start, int& a, int& b)
{
    if (start >= value.length() || ((value.length() - start) & 1))
        return false;

    std::string text;

    for (unsigned i = start; i + 1 < value.length(); i += 2) {
        int high = nthHexValue(value[i]);
        int low = nthHexValue(value[i + 1]);

        if (high < 0 || low < 0)
            return false;
        text += (char)((high << 4) | low);
    }

    return parseNthExpression(text.c_str(), a, b);
}
void CSSSelector::extractPseudoType() const
{
    if (m_match != PseudoClass && m_match != PseudoElement)
        return;

    static AtomicString active("active");
    static AtomicString after("after");
    static AtomicString anyLink("-webkit-any-link");
    static AtomicString autofill("-webkit-autofill");
    static AtomicString before("before");
    static AtomicString checked("checked");
    static AtomicString fileUploadButton("-webkit-file-upload-button");
    static AtomicString disabled("disabled");
    static AtomicString drag("-webkit-drag");
    static AtomicString dragAlias("-khtml-drag"); // was documented with this name in Apple documentation, so keep an alias
    static AtomicString empty("empty");
    static AtomicString enabled("enabled");
    static AtomicString firstChild("first-child");
    static AtomicString firstLetter("first-letter");
    static AtomicString firstLine("first-line");
    static AtomicString firstOfType("first-of-type");
    static AtomicString focus("focus");
    static AtomicString focusVisible("focus-visible");
    static AtomicString focusWithin("focus-within");
    static AtomicString fullPageMedia("-webkit-full-page-media");
    static AtomicString hover("hover");
    static AtomicString host("host");
    static AtomicString indeterminate("indeterminate");
    static AtomicString link("link");
    static AtomicString lang("lang(");
    static AtomicString notStr("not(");
    static AtomicString root("root");
    static AtomicString searchCancelButton("-webkit-search-cancel-button");
    static AtomicString searchDecoration("-webkit-search-decoration");
    static AtomicString searchResultsDecoration("-webkit-search-results-decoration");
    static AtomicString searchResultsButton("-webkit-search-results-button");
    static AtomicString selection("selection");
    static AtomicString sliderThumb("-webkit-slider-thumb");
    static AtomicString target("target");
    static AtomicString visited("visited");

    bool element = false; // pseudo-element
    bool compat = false; // single colon compatbility mode

    m_pseudoType = PseudoUnknown;

    /* Rewritten structural pseudo-classes (see rewriteNthSelectors()). */
    if (m_value.length() > 8 && m_value[0] == '-' && m_value[1] == 'a'
        && m_value[2] == 'g' && m_value[3] == 'b' && m_value[4] == '-') {
        const String& rewritten = m_value;

        if (rewritten == "-agb-only-child") {
            m_pseudoType = PseudoOnlyChild;
        } else if (rewritten == "-agb-only-of-type") {
            m_pseudoType = PseudoOnlyOfType;
        } else {
            static const struct { const char* prefix; unsigned length; PseudoType type; } kinds[] = {
                { "-agb-nth-lc-", 12, PseudoNthLastChild },
                { "-agb-nth-lt-", 12, PseudoNthLastOfType },
                { "-agb-nth-c-", 11, PseudoNthChild },
                { "-agb-nth-t-", 11, PseudoNthOfType }
            };

            for (unsigned k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
                if (rewritten.startsWith(String(kinds[k].prefix))) {
                    if (decodeNthArgument(rewritten, kinds[k].length, m_nthA, m_nthB))
                        m_pseudoType = kinds[k].type;
                    break;
                }
            }
        }
    }
    if (m_value == active)
        m_pseudoType = PseudoActive;
    else if (m_value == after) {
        m_pseudoType = PseudoAfter;
        element = true;
        compat = true;
    } else if (m_value == anyLink)
        m_pseudoType = PseudoAnyLink;
    else if (m_value == autofill)
        m_pseudoType = PseudoAutofill;
    else if (m_value == before) {
        m_pseudoType = PseudoBefore;
        element = true;
        compat = true;
    } else if (m_value == checked)
        m_pseudoType = PseudoChecked;
    else if (m_value == fileUploadButton) {
        m_pseudoType = PseudoFileUploadButton;
        element = true;
    } else if (m_value == disabled)
        m_pseudoType = PseudoDisabled;
    else if (m_value == drag || m_value == dragAlias)
        m_pseudoType = PseudoDrag;
    else if (m_value == enabled)
        m_pseudoType = PseudoEnabled;
    else if (m_value == empty)
        m_pseudoType = PseudoEmpty;
    else if (m_value == firstChild)
        m_pseudoType = PseudoFirstChild;
    else if (m_value == firstLetter) {
        m_pseudoType = PseudoFirstLetter;
        element = true;
        compat = true;
    } else if (m_value == firstLine) {
        m_pseudoType = PseudoFirstLine;
        element = true;
        compat = true;
    } else if (m_value == firstOfType)
        m_pseudoType = PseudoFirstOfType;
    else if (m_value == focus)
        m_pseudoType = PseudoFocus;
    else if (m_value == focusVisible)
        m_pseudoType = PseudoFocusVisible;
    else if (m_value == focusWithin)
        m_pseudoType = PseudoFocusWithin;
    else if (m_value == fullPageMedia)
        m_pseudoType = PseudoFullPageMedia;
    else if (m_value == hover)
        m_pseudoType = PseudoHover;
    else if (m_value == host)
        m_pseudoType = PseudoHost;
    else if (m_value == indeterminate)
        m_pseudoType = PseudoIndeterminate;
    else if (m_value == link)
        m_pseudoType = PseudoLink;
    else if (m_value == lang)
        m_pseudoType = PseudoLang;
    else if (m_value == notStr)
        m_pseudoType = PseudoNot;
    else if (m_value == root)
        m_pseudoType = PseudoRoot;
    else if (m_value == searchCancelButton) {
        m_pseudoType = PseudoSearchCancelButton;
        element = true;
    } else if (m_value == searchDecoration) {
        m_pseudoType = PseudoSearchDecoration;
        element = true;
    } else if (m_value == searchResultsDecoration) {
        m_pseudoType = PseudoSearchResultsDecoration;
        element = true;
    } else if (m_value == searchResultsButton) {
        m_pseudoType = PseudoSearchResultsButton;
        element = true;
    }  else if (m_value == selection) {
        m_pseudoType = PseudoSelection;
        element = true;
    } else if (m_value == sliderThumb) {
        m_pseudoType = PseudoSliderThumb;
        element = true;
    } else if (m_value == target)
        m_pseudoType = PseudoTarget;
    else if (m_value == visited)
        m_pseudoType = PseudoVisited;

    if (m_match == PseudoClass && element) {
        if (!compat) 
            m_pseudoType = PseudoUnknown;
        else 
           m_match = PseudoElement;
    } else if (m_match == PseudoElement && !element)
        m_pseudoType = PseudoUnknown;
}

bool CSSSelector::operator==(const CSSSelector& other)
{
    const CSSSelector* sel1 = this;
    const CSSSelector* sel2 = &other;

    while (sel1 && sel2) {
        if (sel1->m_tag != sel2->m_tag || sel1->m_attr != sel2->m_attr ||
             sel1->relation() != sel2->relation() || sel1->m_match != sel2->m_match ||
             sel1->m_value != sel2->m_value ||
             sel1->pseudoType() != sel2->pseudoType() ||
             sel1->m_argument != sel2->m_argument)
            return false;
        sel1 = sel1->m_tagHistory;
        sel2 = sel2->m_tagHistory;
    }

    if (sel1 || sel2)
        return false;

    return true;
}

/* an+b back to CSS text ("odd"/"even"/"2n+1"/"3"), used by selectorText() so
 * CSSOM shows the selector the author wrote, not the rewritten ident. */
static String nthExpressionText(int a, int b)
{
    if (a == 0)
        return String::number(b);
    if (a == 2 && b == 1)
        return "odd";
    if (a == 2 && b == 0)
        return "even";

    String text;

    if (a == 1)
        text = "";
    else if (a == -1)
        text = "-";
    else
        text = String::number(a);

    text += "n";

    if (b != 0) {
        text += b > 0 ? "+" : "";
        text += String::number(b);
    }

    return text;
}

String CSSSelector::selectorText() const
{
    String str = "";

    const AtomicString& prefix = m_tag.prefix();
    const AtomicString& localName = m_tag.localName();
    if (m_match == CSSSelector::None || !prefix.isNull() || localName != starAtom) {
        if (prefix.isNull())
            str = localName;
        else
            str = prefix + "|" + localName;
    }

    const CSSSelector* cs = this;
    while (true) {
        if (cs->m_match == CSSSelector::Id) {
            str += "#";
            str += cs->m_value;
        } else if (cs->m_match == CSSSelector::Class) {
            str += ".";
            str += cs->m_value;
        } else if (cs->m_match == CSSSelector::PseudoClass) {
            CSSSelector::PseudoType type = cs->pseudoType();

            if (type == CSSSelector::PseudoNthChild || type == CSSSelector::PseudoNthOfType
                || type == CSSSelector::PseudoNthLastChild || type == CSSSelector::PseudoNthLastOfType) {
                const char* name = type == CSSSelector::PseudoNthChild ? "nth-child"
                                 : type == CSSSelector::PseudoNthOfType ? "nth-of-type"
                                 : type == CSSSelector::PseudoNthLastChild ? "nth-last-child"
                                 : "nth-last-of-type";

                str += ":";
                str += name;
                str += "(";
                str += nthExpressionText(cs->nthA(), cs->nthB());
                str += ")";
            } else if (type == CSSSelector::PseudoOnlyChild) {
                str += ":only-child";
            } else if (type == CSSSelector::PseudoOnlyOfType) {
                str += ":only-of-type";
            } else {
                str += ":";
                str += cs->m_value;
                if (type == CSSSelector::PseudoNot) {
                    if (CSSSelector* subSel = cs->m_simpleSelector)
                        str += subSel->selectorText();
                    str += ")";
                } else if (type == CSSSelector::PseudoLang) {
                    str += cs->m_argument;
                    str += ")";
                }
            }
        } else if (cs->m_match == CSSSelector::PseudoElement) {
            str += "::";
            str += cs->m_value;
        } else if (cs->hasAttribute()) {
            str += "[";
            const AtomicString& prefix = cs->m_attr.prefix();
            if (!prefix.isNull())
                str += prefix + "|";
            str += cs->m_attr.localName();
            switch (cs->m_match) {
                case CSSSelector::Exact:
                    str += "=";
                    break;
                case CSSSelector::Set:
                    // set has no operator or value, just the attrName
                    str += "]";
                    break;
                case CSSSelector::List:
                    str += "~=";
                    break;
                case CSSSelector::Hyphen:
                    str += "|=";
                    break;
                case CSSSelector::Begin:
                    str += "^=";
                    break;
                case CSSSelector::End:
                    str += "$=";
                    break;
                case CSSSelector::Contain:
                    str += "*=";
                    break;
                default:
                    break;
            }
            if (cs->m_match != CSSSelector::Set) {
                str += "\"";
                str += cs->m_value;
                str += "\"]";
            }
        }
        if (cs->relation() != CSSSelector::SubSelector || !cs->m_tagHistory)
            break;
        cs = cs->m_tagHistory;
    }

    if (cs->m_tagHistory) {
        String tagHistoryText = cs->m_tagHistory->selectorText();
        if (cs->relation() == CSSSelector::DirectAdjacent)
            str = tagHistoryText + " + " + str;
        else if (cs->relation() == CSSSelector::IndirectAdjacent)
            str = tagHistoryText + " ~ " + str;
        else if (cs->relation() == CSSSelector::Child)
            str = tagHistoryText + " > " + str;
        else
            // Descendant
            str = tagHistoryText + " " + str;
    }

    return str;
}

} // namespace WebCore
