/* App Realm M4 fixture: opens a capability-restricted child that obtains a
 * dialog folder handle and starts watching it, then closes. The child's handle
 * must be invalidated by the host on window destruction (E_HANDLE_CLOSED),
 * while the App Realm's own handle keeps working. */
(function () {
  var R = {
    realm: host.realm,
    currentIsNull: host.window.current === null,
    opened: false,
    childId: 0,
    childClosed: false,
    childFile: null,
    childHandleId: null,
    listCode: null,
    parentListOk: false,
    errors: []
  };
  var childId = 0;
  var childClosed = false;
  var dataRoot = null;
  var cleanupDone = false;
  var releaseCleanup = null;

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
    return host.__test.report('native-main-m4', R);
  }

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
  function poll(fn, timeoutMs) {
    var deadline = Date.now() + timeoutMs;
    return new Promise(function (resolve) {
      function tick() {
        if (fn()) { resolve(true); return; }
        if (Date.now() >= deadline) { resolve(false); return; }
        setTimeout(tick, 70);
      }
      tick();
    });
  }

  host.window.on('closed', function (payload) {
    if (payload && payload.windowId === childId) childClosed = true;
  });

  host.fs.root('data').then(function (root) {
    dataRoot = root;
    return host.window.open({
      entry: 'child.html',
      title: 'M4 Child',
      size: [460, 320],
      capabilities: { dialog: true, fs: true, paths: true }
    });
  }).then(function (res) {
    R.opened = true;
    R.childId = res.windowId;
    childId = res.windowId;
    return new Promise(function (resolve) {
      function waitFile(deadline) {
        dataRoot.readText('child-handle.txt').then(function (t) {
          R.childFile = t;
          resolve(true);
        }, function () {
          if (Date.now() >= deadline) { resolve(false); return; }
          setTimeout(function () { waitFile(deadline); }, 70);
        });
      }
      waitFile(Date.now() + 5000);
    });
  }).then(function (found) {
    if (!found) { R.errors.push('child-file-missing'); return; }
    R.childHandleId = parseInt(R.childFile, 10);
    function waitClosed(deadline) {
      if (childClosed) return Promise.resolve(true);
      if (Date.now() >= deadline) return Promise.resolve(false);
      return sleep(70).then(function () { return waitClosed(deadline); });
    }
    return waitClosed(Date.now() + 5000).then(function (closed) {
      R.childClosed = closed;
      if (!closed) { R.errors.push('child-not-closed'); return; }
      return host.__test.rawCall('fs', 'list', [R.childHandleId]).then(function () {
        R.listCode = 'resolved';
      }, function (e) {
        R.listCode = codeOf(e);
      });
    }).then(function () {
      return dataRoot.list();
    }).then(function (entries) {
      R.parentListOk = Array.isArray(entries);
    }, function (e) {
      R.errors.push('parent-list:' + codeOf(e));
    });
  }).then(function () {
    return finish();
  }, function (e) {
    R.errors.push('fatal:' + codeOf(e));
    return finish();
  });
})();