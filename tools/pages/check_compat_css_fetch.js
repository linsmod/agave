/* Session Explorer gaps (2026-12-26): fetch(URL), shadow :host cascade,
 * runtime calc(var()), dvh/svh/lvh, color-mix(), :focus-visible, CSS.supports.
 * tools/run_layout_tests.ps1 asserts each `key=value` below. */
(function () {
  var out = [];

  function rectOf(el) {
    var r = el.getBoundingClientRect();
    return Math.round(r.width) + 'x' + Math.round(r.height);
  }

  /* ---- shadow :host vs outer document cascade ------------------------- */
  var host = document.getElementById('host');
  var sh = host.attachShadow({ mode: 'open' });
  sh.innerHTML = '<style>:host(.is-host) { display: block; position: relative; overflow: hidden; }</style>' +
                 '<div id="inner">inside</div>';
  host.classList.add('is-host');
  var hostCS = getComputedStyle(host);
  out.push('host=' + hostCS.position + ',' + rectOf(host));

  /* ---- fetch() accepts a URL object and Request-like {url} ------------ */
  var fetchPromise = Promise.all([
    fetch(new URL('data:text/plain,hi')).then(function (r) { return r.text().then(function (t) { return r.status + ':' + t; }); }),
    fetch({ url: 'data:text/plain,req' }).then(function (r) { return r.text().then(function (t) { return r.status + ':' + t; }); })
  ]);

  /* ---- calc(var()) follows runtime custom property overrides ---------- */
  var wrap = document.getElementById('wrap');
  var width1 = document.getElementById('width1');
  out.push('calcStatic=' + getComputedStyle(width1).width + ',' + rectOf(width1));
  wrap.style.setProperty('--a', '300px');
  out.push('calcRuntime=' + getComputedStyle(width1).width + ',' + rectOf(width1));

  var width2 = document.getElementById('width2');
  out.push('calcOwnStatic=' + getComputedStyle(width2).width);
  width2.style.setProperty('--x', '250px');
  out.push('calcOwnRuntime=' + getComputedStyle(width2).width);

  var chain = document.getElementById('chain');
  out.push('calcChainStatic=' + getComputedStyle(chain).width);
  chain.style.setProperty('--unit', '600px');
  out.push('calcChainRuntime=' + getComputedStyle(chain).width);

  /* ---- dvh / svh / lvh follow the viewport ---------------------------- */
  var vh = Math.round(innerHeight);
  out.push('dvh=' + (Math.round(document.getElementById('vhbox').getBoundingClientRect().height) === vh) +
           ',' + (Math.round(document.getElementById('svhbox').getBoundingClientRect().height) === Math.round(vh / 2)) +
           ',' + (Math.round(document.getElementById('lvhcalc').getBoundingClientRect().height) === vh - 100));

  /* ---- color-mix(in srgb, ...) ---------------------------------------- */
  function parseRGBA(s) {
    var m = String(s).match(/-?\d+(?:\.\d+)?/g);
    if (!m || m.length < 3) return null;
    return [parseFloat(m[0]), parseFloat(m[1]), parseFloat(m[2]), m.length > 3 ? parseFloat(m[3]) : 1];
  }
  function near(a, b, tol) { return Math.abs(a - b) <= tol; }
  function colCheck(el, exp) {
    var cs = getComputedStyle(el).backgroundColor;
    var c = parseRGBA(cs);
    if (!c) return 'BAD(' + cs + ')';
    return (near(c[0], exp[0], 1) && near(c[1], exp[1], 1) && near(c[2], exp[2], 1) && near(c[3], exp[3], 0.01))
      ? 'ok' : ('BAD(' + cs + ')');
  }
  out.push('cm1=' + colCheck(document.getElementById('cm1'), [128, 0, 128, 1]));
  out.push('cm2=' + colCheck(document.getElementById('cm2'), [37, 42, 50, 0.62]));
  var cm3 = document.getElementById('cm3');
  out.push('cm3Static=' + colCheck(cm3, [228, 178, 128, 1]));
  var mixwrap = document.getElementById('mixwrap');
  mixwrap.style.setProperty('--c', 'rgb(0, 200, 100)');
  out.push('cm3Runtime=' + colCheck(cm3, [128, 228, 178, 1]));
  var shadow = getComputedStyle(document.getElementById('cm4')).boxShadow;
  out.push('cm4=' + ((shadow && shadow !== 'none' && /rgba?\(/.test(shadow)) ? 'ok' : ('BAD(' + shadow + ')')));

  /* ---- :focus-visible and mixed hover/focus-visible selector rules ---- */
  var fvbtn = document.getElementById('fvbtn');
  var fvrule = document.getElementById('fvrule');
  out.push('fvStatic=' + getComputedStyle(fvbtn).color + ',' + getComputedStyle(fvrule).backgroundColor);
  fvbtn.focus();
  out.push('fvBtnFocus=' + getComputedStyle(fvbtn).color);
  fvbtn.blur();
  out.push('fvBtnBlur=' + getComputedStyle(fvbtn).color);
  fvrule.focus();
  out.push('fvRuleFocus=' + getComputedStyle(fvrule).backgroundColor);
  fvrule.blur();

  /* ---- CSS.supports accuracy ------------------------------------------ */
  out.push('supports=' + CSS.supports('display', 'grid') + ',' +
           CSS.supports('display', 'inline-grid') + ',' +
           CSS.supports('inset', '0') + ',' +
           CSS.supports('height', '100dvh') + ',' +
           CSS.supports('selector(:focus-visible)') + ',' +
           CSS.supports('display', 'not-a-display'));

  fetchPromise.then(function (res) {
    out.push('fetch=' + res.join('/'));
    probeExit(out.join(' '));
  }).catch(function (e) {
    out.push('fetch=ERR(' + e + ')');
    probeExit(out.join(' '));
  });
})();