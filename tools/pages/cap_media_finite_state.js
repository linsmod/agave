/* Finite-stream playback probe (streamMode="finite" on an RTSP source):
 * mode round-trip, clock advances, pause freezes, resume continues. Uses the
 * normal streaming fixture (no close) so `ended` must stay 0. */
(function () {
  var el = document.getElementById('v');
  var events = [];
  ['playing', 'pause', 'error', 'ended'].forEach(function (t) {
    el.addEventListener(t, function () { if (events.length < 40) events.push(t); });
  });
  function now() { return (new Date()).getTime(); }
  function poll(cond, cb, ms) {
    var t0 = now();
    (function step() {
      if (cond()) return cb(true);
      if (now() - t0 >= ms) return cb(false);
      setTimeout(step, 100);
    })();
  }
  function snap(tag) {
    return tag + ': ct=' + el.currentTime.toFixed(3)
      + ' paused=' + (el.paused ? 1 : 0) + ' ended=' + (el.ended ? 1 : 0)
      + ' mode=' + el.streamMode
      + ' real=' + el._agbRealPlayback
      + ' rs=' + el.readyState + ' err=' + (el.error ? el.error.code : 'null');
  }
  setTimeout(function () {
    var out = [];
    el.streamMode = 'finite';
    out.push('modeSet=' + (el.streamMode === 'finite' ? 1 : 0));
    el.play();
    poll(function () {
      return el._agbRealPlayback && el.currentTime > 0.8 && el.readyState >= 3;
    }, function (ready) {
      out.push('ready=' + (ready ? 1 : 0));
      out.push(snap('afterPlay'));
      var ctAtPause = el.currentTime;
      el.pause();
      setTimeout(function () {
        out.push('pauseDrift=' + Math.abs(el.currentTime - ctAtPause).toFixed(3));
        var ctAtResume = el.currentTime;
        var t0 = now();
        el.play();
        setTimeout(function () {
          var elapsed = (now() - t0) / 1000;
          var advanced = el.currentTime - ctAtResume;
          out.push('resumed: advanced=' + advanced.toFixed(3) + ' elapsed=' + elapsed.toFixed(2));
          out.push(snap('final'));
          out.push('events=' + events.join(','));
          probeExit(out.join(' || '));
        }, 1200);
      }, 600);
    }, 14000);
  }, 200);
})();