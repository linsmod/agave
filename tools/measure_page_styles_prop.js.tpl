(function () {
  var prop = 'PROP_NAME';
  var sels = [
    'html', 'body', 'main', 'h1', 'form', 'input', 'input#q', 'p', 'p.hint',
    '.watermark', '.watermark svg', 'section', 'section:nth-of-type(1)',
    'h2', '.row', '.row > div', '.row > div > div', '.dd', '.dd-btn', '.dd-menu',
    '.dd-item', 'code', 'label.opt', 'input[type=radio]', 'input[type=range]',
    'textarea', 'button', 'a', 'table', 'thead th', 'tbody td', 'tbody tr'
  ];
  var items = [];
  for (var s = 0; s < sels.length; s++) {
    var els;
    try { els = document.querySelectorAll(sels[s]); } catch (e) { continue; }
    var n = Math.min(els.length, 4);
    for (var i = 0; i < n; i++) {
      var el = els[i];
      var cs = getComputedStyle(el);
      items.push({ k: sels[s] + (els.length > 1 ? '#' + i : ''), v: cs[prop] });
    }
  }
  var res = { prop: prop, items: items };
  var text = JSON.stringify(res);
  var size = 700, parts = Math.ceil(text.length / size);
  for (var c = 0; c < parts; c++)
    console.log('MPART|' + c + '|' + parts + '|' + text.substr(c * size, size));
})();
