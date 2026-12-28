/* Finite-stream natural end probe: fixture server closes after --close-after.
 * In streamMode="finite" the decoder exit must surface as `ended` with
 * paused=1, err=null and no `error` event. */
(function () {
  var el = document.getElementById('v');
  var sawEnded = 0, sawError = 0;
  el.addEventListener('ended', function () { sawEnded = 1; });
  el.addEventListener('error', function () { sawError = 1; });
  function now() { return (new Date()).getTime(); }
  setTimeout(function () {
    var out = ['modeGet=' + el.streamMode];
    el.streamMode = 'finite';
    out.push('modeAfter=' + el.streamMode);
    el.play();
    var t0 = now();
    (function step() {
      if (sawEnded || sawError || now() - t0 > 14000) {
        out.push('endedEvent=' + sawEnded + ' errorEvent=' + sawError);
        out.push('ended=' + (el.ended ? 1 : 0) + ' paused=' + (el.paused ? 1 : 0)
          + ' err=' + (el.error ? el.error.code : 'null')
          + ' rs=' + el.readyState + ' ns=' + el.networkState
          + ' ct=' + el.currentTime.toFixed(2)
          + ' srcKept=' + (el.getAttribute('src') ? 1 : 0));
        probeExit(out.join(' || '));
        return;
      }
      setTimeout(step, 100);
    })();
  }, 200);
})();