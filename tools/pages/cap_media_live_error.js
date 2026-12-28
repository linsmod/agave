/* Live disconnect / reconnect probe.
 * The fixture server drops the connection a few seconds after PLAY. The page
 * waits for the error event, checks code=2 / ended=0, then (when ?reconnect=1)
 * calls load()+play() again and verifies the element recovers and advances. */
(function () {
  var el = document.getElementById('v');
  var query = location.search;
  var wantReconnect = query.indexOf('reconnect=1') >= 0;
  var events = [];
  var gotError = false;
  var out = [];

  ['playing', 'pause', 'error', 'ended'].forEach(function (t) {
    el.addEventListener(t, function () {
      if (events.length < 40) events.push(t);
      if (t === 'error') gotError = true;
    });
  });

  function now() { return (new Date()).getTime(); }

  function poll(cond, cb, timeoutMs) {
    var t0 = now();
    (function step() {
      if (cond()) return cb(true);
      if (now() - t0 >= timeoutMs) return cb(false);
      setTimeout(step, 100);
    })();
  }

  setTimeout(function () {
    el.play();

    poll(function () { return gotError || el.error != null; }, function (sawError) {
      out.push('errorEvent=' + (sawError ? 1 : 0));
      out.push('err=' + (el.error ? el.error.code : 'null'));
      out.push('ended=' + (el.ended ? 1 : 0));
      out.push('paused=' + (el.paused ? 1 : 0));
      out.push('rs=' + el.readyState);
      out.push('ns=' + el.networkState);
      out.push('srcKept=' + (el.getAttribute('src') ? 1 : 0));

      if (!wantReconnect) {
        out.push('events=' + events.join(','));
        probeExit(out.join(' || '));
        return;
      }

      gotError = false;
      el.load();
      el.play();

      poll(function () {
        return gotError
          || (el._agbRealPlayback && el.currentTime > 0.6 && el.readyState >= 3 && !el.error);
      }, function (recovered) {
        out.push('recovered=' + (recovered ? 1 : 0));
        out.push('errAfter=' + (el.error ? el.error.code : 'null'));
        out.push('ctAfter=' + el.currentTime.toFixed(3));
        out.push('durAfter=' + el.duration.toFixed(2));
        out.push('dimAfter=' + el.videoWidth + 'x' + el.videoHeight);
        out.push('endedAfter=' + (el.ended ? 1 : 0));
        out.push('events=' + events.join(','));
        probeExit(out.join(' || '));
      }, 14000);
    }, 14000);
  }, 200);
})();