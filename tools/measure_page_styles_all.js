(function () {
  var sels = [
    'html', 'body', 'main', 'h1', 'form', 'input', 'input#q', 'p', 'p.hint',
    '.watermark', '.watermark svg', 'section', 'section:nth-of-type(1)',
    'h2', '.row', '.row > div', '.row > div > div', '.dd', '.dd-btn', '.dd-menu',
    '.dd-item', 'code', 'label.opt', 'input[type=radio]', 'input[type=range]',
    'textarea', 'button', 'a', 'table', 'thead th', 'tbody td', 'tbody tr'
  ];
  var props = [
    'display', 'position', 'width', 'height',
    'marginTop', 'marginBottom', 'marginLeft', 'marginRight',
    'paddingTop', 'paddingBottom', 'paddingLeft', 'paddingRight',
    'borderTopWidth', 'borderLeftWidth', 'borderTopLeftRadius',
    'fontSize', 'lineHeight', 'fontWeight', 'letterSpacing', 'textTransform',
    'textAlign', 'color', 'backgroundColor', 'boxShadow', 'transform', 'opacity',
    'flexDirection', 'alignItems', 'justifyContent', 'gap',
    'maxWidth', 'minWidth', 'flexGrow', 'flexShrink', 'flexBasis',
    'filter', 'visibility', 'overflowX', 'wordBreak', 'whiteSpace'
  ];
  var out = [];
  for (var s = 0; s < sels.length; s++) {
    var els;
    try { els = document.querySelectorAll(sels[s]); } catch (e) { continue; }
    var n = Math.min(els.length, 4);
    for (var i = 0; i < n; i++) {
      var el = els[i];
      var r = el.getBoundingClientRect();
      var cs = getComputedStyle(el);
      var o = {
        key: sels[s] + (els.length > 1 ? '#' + i : ''),
        tag: el.tagName,
        id: el.id || '',
        cls: (typeof el.className === 'string' ? el.className : ''),
        rect: [r.left, r.top, r.width, r.height]
      };
      for (var p = 0; p < props.length; p++)
        o[props[p]] = cs[props[p]];
      out.push(o);
    }
  }
  var res = { viewport: [innerWidth, innerHeight], dpr: devicePixelRatio, items: out };
  var text = JSON.stringify(res);
  /* The agave console truncates long lines (~1.8 KB), so ship the payload in
   * numbered chunks; debug/diff_internal.py concatenates them again. */
  var size = 700, parts = Math.ceil(text.length / size);
  for (var k = 0; k < parts; k++)
    console.log('RESULTCHUNK|' + k + '|' + parts + '|' + text.substr(k * size, size));
})();
