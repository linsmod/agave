/* Report for scroll_flex_preserve.html: layout changes inside a flex:1 1 auto
 * overflow:auto item must preserve a still-valid scrollTop without transient
 * scroll events, and clamp once when the new range is smaller. */
probeExit(window.__scrollFlexResult || 'MISSING_RESULT');