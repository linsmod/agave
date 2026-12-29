/* App Realm M9.2 fixture: multi-window WindowHandle lifecycle, get/list,
   event attribution, closed-handle E_HANDLE_CLOSED, View get/list denial. */
(function () {
  var R = {
    host: (typeof host === 'object' && !!host && host.__agaveHost === true),
    realm: host.realm,
    currentIsNull: host.window.current === null
  };
  var steps = {};
  var handleEvents = [];
  var globalEvents = [];
  var child = null;
  var childId = 0;
  var closedFired = false;
  var cleanupDone = false;
  var releaseCleanup = null;

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

  host.lifecycle.on('before-quit', function (ctx) {
    if (!cleanupDone) {
      ctx.wait(new Promise(function (resolve) { releaseCleanup = resolve; }));
    }
  });

  host.window.on('closed', function (p) {
    globalEvents.push({ name: 'closed', windowId: p && p.windowId });
    if (p && p.windowId === childId) closedFired = true;
  });
  host.window.on('minimize', function (p) {
    globalEvents.push({ name: 'minimize', windowId: p && p.windowId });
  });

  function waitClosed() {
    var started = Date.now();
    return new Promise(function (resolve) {
      (function tick() {
        if (closedFired || Date.now() - started > 3000) return resolve();
        setTimeout(tick, 60);
      })();
    });
  }

  function finish() {
    cleanupDone = true;
    if (releaseCleanup) {
      var release = releaseCleanup;
      releaseCleanup = null;
      release();
    }
  }

  host.app.info().then(function () {
    return host.window.open({
      entry: 'child.html',
      title: 'M9 Child',
      size: [420, 300],
      capabilities: { window: ['state', 'setTitle', 'close'], paths: ['data'] }
    });
  }).then(function (h) {
    child = h;
    childId = h.id;
    R.handle = {
      id: h.id,
      windowId: h.windowId,
      idMatch: h.id === h.windowId,
      title: h.title,
      state: h.state
    };
    child.on('closed', function (p) {
      handleEvents.push({ name: 'closed', windowId: p && p.windowId });
    });
    child.on('minimize', function (p) {
      handleEvents.push({ name: 'minimize', windowId: p && p.windowId });
    });
    return host.__test.report('m9-handle', R);
  }).then(function () {
    return sleep(300);
  }).then(function () {
    return child.getState();
  }).then(function (s) {
    steps.stateOpen = { id: s.id, title: s.title, closed: s.closed };
    return child.setTitle('M9 Child Renamed');
  }).then(function () { return child.getState(); })
  .then(function (s) {
    steps.titleAfter = { title: s.title };
    return child.minimize();
  }).then(function () { return sleep(140); })
  .then(function () { return child.getState(); })
  .then(function (s) {
    steps.minimized = { minimized: s.minimized };
    return child.restore();
  }).then(function () { return sleep(140); })
  .then(function () { return child.maximize(); })
  .then(function () { return sleep(140); })
  .then(function () { return child.getState(); })
  .then(function (s) {
    steps.maximized = { maximized: s.maximized };
    return child.restore();
  }).then(function () { return sleep(140); })
  .then(function () { return child.setFullscreen(true); })
  .then(function () { return sleep(140); })
  .then(function () { return child.getState(); })
  .then(function (s) {
    steps.fullscreen = { fullscreen: s.fullscreen };
    return child.setFullscreen(false);
  }).then(function () { return sleep(140); })
  .then(function () { return child.focus(); })
  .then(function () { return host.window.get(childId); })
  .then(function (h2) {
    steps.got = { id: h2.id, windowId: h2.windowId, idMatch: h2.id === childId };
    return host.window.list();
  }).then(function (arr) {
    steps.listIds = arr.map(function (w) { return w.id; });
    return host.window.get(99999);
  }).then(function () { steps.getBadCode = 'resolved'; }, function (e) { steps.getBadCode = codeOf(e); })
  .then(function () { return host.__test.report('m9-controls', { steps: steps, childId: childId }); })
  .then(function () { return child.close(); })
  .then(function () { return waitClosed(); })
  .then(function () {
    var after = { handleEvents: handleEvents, globalEvents: globalEvents };
    function attempt(label, fn) {
      return fn().then(function () { after[label] = 'resolved'; }, function (e) { after[label] = codeOf(e); });
    }
    return attempt('stateClosed', function () { return child.getState(); })
      .then(function () { return attempt('titleClosed', function () { return child.setTitle('x'); }); })
      .then(function () { return attempt('closeClosed', function () { return child.close(); }); })
      .then(function () { return attempt('getClosed', function () { return host.window.get(childId); }); })
      .then(function () { return host.window.list(); })
      .then(function (arr) { after.listIds = arr.map(function (w) { return w.id; }); })
      .then(function () { return after; });
  }).then(function (after) {
    return host.__test.report('m9-after-close', after);
  }).then(function () {
    finish();
  }, function () {
    finish();
  });
})();
