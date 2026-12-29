/* App Realm M11 fixture: host manifest frame=system; child opened with frame=custom
   override; invalid frame/constraint options rejected with E_BAD_ARG. */
(function () {
  var R = {
    realm: host.realm,
    currentIsNull: host.window.current === null
  };
  var bad = {};
  var child = null;
  var released = false;
  var cleanupDone = false;
  var releaseCleanup = null;

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }

  host.lifecycle.on('before-quit', function (ctx) {
    if (!cleanupDone) {
      ctx.wait(new Promise(function (resolve) { releaseCleanup = resolve; }));
    }
  });

  function finish() {
    cleanupDone = true;
    if (releaseCleanup) {
      var release = releaseCleanup;
      releaseCleanup = null;
      release();
    }
  }

  host.window.open({
    entry: 'child.html',
    title: 'M11 Custom Child',
    size: [420, 300],
    frame: 'custom'
  }).then(function (h) {
    child = h;
    var d = Object.getOwnPropertyDescriptor(h, 'frame');
    R.handle = {
      id: h.id,
      frame: h.frame,
      descriptorWritable: !!(d && d.writable === true)
    };
    return host.__test.report('m11-handle', R);
  }).then(function () {
    return host.window.open({ entry: 'child.html', frame: 'native' }).then(
      function () { bad.frame = 'resolved'; },
      function (e) { bad.frame = codeOf(e); });
  }).then(function () {
    return host.window.open({ entry: 'child.html', resizable: 'yes' }).then(
      function () { bad.resizable = 'resolved'; },
      function (e) { bad.resizable = codeOf(e); });
  }).then(function () {
    return host.__test.report('m11-bad-options', bad);
  }).then(function () {
    return new Promise(function (resolve) { setTimeout(resolve, 6500); });
  }).then(function () {
    finish();
    return host.app.quit();
  }, function (e) {
    bad.error = String(e);
    return host.__test.report('m11-bad-options', bad).then(function () {
      finish();
      return host.app.quit();
    });
  });
})();