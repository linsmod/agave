/* Drives a rAF loop for N ms and reports frames + elapsed time via probeExit. */
(function () {
  var el = document.getElementById('dot');
  var textEl = document.getElementById('cursor');
  var mode = (location.hash || '#scroll').slice(1);
  var n = 0;
  var t0 = (window.performance && performance.now) ? performance.now() : Date.now();
  var deadline = t0 + 2500;
  function tick() {
    n++;
    if (mode === 'scroll') {
      var max = Math.max(1, document.documentElement.scrollHeight - window.innerHeight);
      var y = (n * 13) % max;
      window.scrollTo(0, y);
    } else if (mode === 'gradient') {
      if (el) el.style.left = (40 + (n % 300)) + 'px';
      if (el) el.style.top = (60 + ((n * 3) % 240)) + 'px';
    } else if (mode === 'text') {
      if (textEl) textEl.style.backgroundColor = (n & 1) ? '#c0392b' : '#1a5fd0';
      document.body.style.color = (n & 1) ? '#202124' : '#3a3f44';
    } else if (mode === 'inline') {
      var tok = document.querySelector('.tok');
      if (tok) tok.style.color = (n & 1) ? '#c0392b' : '#1a5fd0';
    } else if (mode === 'full') {
      if (document.body) document.body.style.color = (n & 1) ? '#202124' : '#3a3f44';
    }
    var now = (window.performance && performance.now) ? performance.now() : Date.now();
    if (now < deadline) {
      requestAnimationFrame(tick);
    } else {
      var ms = now - t0;
      probeExit('mode=' + mode + ' frames=' + n + ' ms=' + Math.round(ms) +
                ' fps=' + (ms > 0 ? (n * 1000 / ms).toFixed(1) : 'n/a'));
    }
  }
  requestAnimationFrame(tick);
})();