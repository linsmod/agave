/* App Realm M11 fixture: frame constraints all false; system buttons hidden
   and programmatic minimize/maximize/close rejected with E_CAPABILITY; quit
   still succeeds despite closable:false. */
(function () {
  var done = false;
  var cleanupDone = false;
  function finish() {
    cleanupDone = true;
    if (releaseCleanup) {
      var release = releaseCleanup;
      releaseCleanup = null;
      release();
    }
  }
  var releaseCleanup = null;

  host.lifecycle.on('before-quit', function (ctx) {
    if (!cleanupDone) {
      ctx.wait(new Promise(function (resolve) { releaseCleanup = resolve; }));
    }
  });

  setTimeout(function () {
    if (done) return;
    done = true;
    finish();
    host.app.quit();
  }, 5200);
})();