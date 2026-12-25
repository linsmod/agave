/* Report for scroll_flex_row_preserve.html: layout changes inside a row
 * flex:1 1 auto overflow:auto item must preserve a still-valid scrollLeft
 * without transient scroll events, and clamp once when the new range is smaller. */
probeExit(window.__scrollFlexRowResult || 'MISSING_RESULT');