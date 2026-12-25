/* 7aa887a regressions:
 *   - elementFromPoint and a real click at the left half of a translateX(-50%)
 *     element must hit that element (not the un-transformed 200..320 strip);
 *   - :focus-within applies on every ancestor of the focused descendant and
 *     reverts on blur, both from a real click and programmatic focus. */
var search = document.getElementById('search');
var titlebar = document.getElementById('titlebar');
var field = document.getElementById('field');
var innerWrap = document.querySelector('.field-inner');
var inner = document.getElementById('inner');
var other = document.getElementById('other');
var out = [];
function cs(el, p) { return getComputedStyle(el).getPropertyValue(p); }
var r = search.getBoundingClientRect();
out.push('search-rect=' + Math.round(r.left) + ',' + Math.round(r.top) + ',' + r.width + 'x' + r.height);
out.push('hit-left=' + (document.elementFromPoint(150, 15) === search));
out.push('hit-right=' + (document.elementFromPoint(250, 15) === search));
out.push('hit-out=' + (document.elementFromPoint(100, 15) === titlebar));
out.push('clicks=' + window.__clicks.join('|'));
out.push('active=' + document.activeElement.id);
out.push('fw-border=' + cs(field, 'border-top-color'));
out.push('fw-bg=' + cs(field, 'background-color'));
out.push('fw-inner=' + cs(innerWrap, 'background-color'));
out.push('fw-other=' + cs(other, 'border-top-color'));
inner.blur();
out.push('blur-active=[' + document.activeElement.id + ']');
out.push('blur-border=' + cs(field, 'border-top-color'));
out.push('blur-bg=' + cs(field, 'background-color'));
out.push('blur-inner=' + cs(innerWrap, 'background-color'));
out.push('blur-other=' + cs(other, 'border-top-color'));
inner.focus();
out.push('refocus-border=' + cs(field, 'border-top-color'));
out.push('refocus-bg=' + cs(field, 'background-color'));
probeExit(out.join('\n'));