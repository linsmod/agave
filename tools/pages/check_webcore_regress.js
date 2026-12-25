/* 60c704e regressions: classList.toggle(force) return value + class state,
 * and inline SVG parsed from HTML (namespace, adjusted attributes, nesting). */
var out = [];
var el = document.getElementById('t');
var cl = el.classList;
var seq = [];
function has(name) { return cl.contains(name) ? 1 : 0; }
seq.push(cl.toggle('x')); has('x') && seq.push(1);          // true, present
seq.push(cl.toggle('x')); has('x') || seq.push(0);          // false, absent
cl.add('x');
seq.push(cl.toggle('x', true));  seq.push(has('x'));        // true, stays
seq.push(cl.toggle('x', false)); seq.push(has('x'));        // false, removed
seq.push(cl.toggle('x', true));  seq.push(has('x'));        // true, added
seq.push(cl.toggle('z', false)); seq.push(has('z'));        // false, stays absent
seq.push(cl.toggle('y', undefined)); seq.push(has('y'));    // true (plain toggle on)
seq.push(cl.toggle('y', undefined)); seq.push(has('y'));    // false (plain toggle off)
seq.push(cl.toggle('w', 1)); seq.push(has('w'));            // true (truthy force)
seq.push(cl.toggle('w', 0)); seq.push(has('w'));            // false (falsy force)
out.push('toggle=' + seq.join(','));
out.push('toggle-types=' + typeof cl.toggle('q') + ',' + typeof cl.toggle('q'));
out.push('toggle-class=' + el.className);

var sv = document.getElementById('sv');
var ns = 'http://www.w3.org/2000/svg';
var xhtml = 'http://www.w3.org/1999/xhtml';
out.push('svg-ns=' + (sv.namespaceURI === ns));
out.push('svg-viewBox=' + sv.getAttribute('viewBox'));
out.push('svg-par=' + sv.getAttribute('preserveAspectRatio'));
out.push('svg-children=' + sv.children.length);
out.push('svg-child-ns=' + (sv.children[0].namespaceURI === ns && sv.children[1].namespaceURI === ns &&
                            sv.children[2].namespaceURI === ns));
var grp = document.getElementById('grp');
out.push('grp-parent=' + (grp.parentNode === sv));
out.push('grp-ns=' + (grp.namespaceURI === ns));
out.push('grp-children=' + grp.children.length + ':' + grp.children[0].id + ',' + grp.children[1].id);
var p1 = document.getElementById('p1'), r1 = document.getElementById('r1'), c1 = document.getElementById('c1');
out.push('svg-nesting=' + (p1.parentNode === grp && r1.parentNode === grp && c1.parentNode === sv));
out.push('svg-path-d=' + p1.getAttribute('d'));
out.push('svg-c1-ns=' + (c1.namespaceURI === ns));
var grad = document.getElementById('grad'), st = document.getElementById('st');
out.push('svg-grad=' + grad.getAttribute('gradientUnits') + ',' + (grad.parentNode === sv.children[0]) +
         ',' + (st.parentNode === grad));
var after = document.getElementById('after');
out.push('after=' + (after.namespaceURI === xhtml) + ',' + (after.parentNode === document.body) +
         ',' + (after.previousElementSibling === sv));
out.push('body-svg-children=' + document.body.getElementsByTagName('svg').length + ':' +
         document.getElementsByTagName('path').length);

/* b6abc4e: per-tick textContent updates must reuse the single text node, and
 * assigning unchanged innerHTML must leave the subtree untouched. */
var tc = document.getElementById('tc');
var tn = tc.firstChild;
tc.textContent = 'updated';
out.push('tc-change=' + (tc.firstChild === tn) + ',' + tc.childNodes.length + ',' + tc.textContent);
tc.textContent = 'updated';
out.push('tc-same=' + (tc.firstChild === tn) + ',' + tc.childNodes.length + ',' + tc.textContent);
tc.textContent = '';
out.push('tc-empty=' + tc.childNodes.length + ',[' + tc.textContent + ']');
var tc2 = document.getElementById('tc2');
tc2.textContent = 'fresh';
out.push('tc-fresh=' + tc2.childNodes.length + ',' + tc2.textContent);

var ih = document.getElementById('ih');
var spanNode = ih.firstChild;
var markup = ih.innerHTML;
ih.innerHTML = markup;
out.push('ih-skip=' + (ih.firstChild === spanNode) + ',' + ih.children.length + ',' + ih.innerHTML);
ih.innerHTML = '<span>alpha</span><b>gamma</b>';
out.push('ih-change=' + (ih.firstChild !== spanNode) + ',' + ih.children.length +
         ',' + ih.children[1].textContent);

probeExit(out.join('\n'));