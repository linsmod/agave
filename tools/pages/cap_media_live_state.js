/* Live-playback state probe: play, pause, verify currentTime/rate are ignored,
 * resume. Runs against tools/pages/cap_media_real.html?src=<rtsp url>.
 * Waits for the real pipeline and the first decoded frames before measuring,
 * because a live source needs probe + ffmpeg analysis time to start. */
(function () {
  var el = document.getElementById('v');
  var events = [];

  ['playing', 'pause', 'error', 'ended', 'seeking', 'seeked'].forEach(function (t) {
    el.addEventListener(t, function () { if (events.length < 40) events.push(t); });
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

  function snap(tag) {
    return tag + ': ct=' + el.currentTime.toFixed(3)
      + ' paused=' + (el.paused ? 1 : 0)
      + ' ended=' + (el.ended ? 1 : 0)
      + ' real=' + el._agbRealPlayback
      + ' rs=' + el.readyState
      + ' ns=' + el.networkState
      + ' dur=' + el.duration.toFixed(2)
      + ' dim=' + el.videoWidth + 'x' + el.videoHeight
      + ' err=' + (el.error ? el.error.code : 'null');
  }

  setTimeout(function () {
    var p = el.play();
    var out = ['promise=' + !!(p && typeof p.then === 'function')];

    poll(function () {
      return el._agbRealPlayback && el.currentTime > 0.8 && el.readyState >= 3;
    }, function (ready) {
      out.push('ready=' + (ready ? 1 : 0));
      out.push(snap('afterPlay'));

      var ctAtPause = el.currentTime;
      el.pause();

      setTimeout(function () {
        out.push('pauseDrift=' + Math.abs(el.currentTime - ctAtPause).toFixed(3));

        var ctAtSeek = el.currentTime;
        el.currentTime = 30;
        el.currentTime = 0;

        setTimeout(function () {
          out.push('seekIgnored=' + (Math.abs(el.currentTime - ctAtSeek) < 0.05 ? 1 : 0));
          out.push('seekCt=' + el.currentTime.toFixed(3));
          out.push('seekEvents=' + (events.indexOf('seeking') < 0 && events.indexOf('seeked') < 0 ? 1 : 0));

          el.playbackRate = 2.0;
          out.push('rate=' + el.playbackRate);

          var ctAtResume = el.currentTime;
          var t0 = now();
          el.play();

          setTimeout(function () {
            var elapsed = (now() - t0) / 1000;
            var advanced = el.currentTime - ctAtResume;
            out.push('resumed: advanced=' + advanced.toFixed(3)
              + ' elapsed=' + elapsed.toFixed(2)
              + ' ended=' + (el.ended ? 1 : 0));
            out.push(snap('final'));
            out.push('events=' + events.join(','));
            probeExit(out.join(' || '));
          }, 1300);
        }, 400);
      }, 600);
    }, 14000);
  }, 200);
})();