/* App Realm M11 fixture: explicit frame=custom keeps frameless behavior. */
(function () {
  var cleanupDone = false;
  var releaseCleanup = null;
  host.lifecycle.on('before-quit', function (ctx) {
    if (!cleanupDone) {
      ctx.wait(new Promise(function (resolve) { releaseCleanup = resolve; }));
    }
  });
  setTimeout(function () {
    cleanupDone = true;
    if (releaseCleanup) {
      var release = releaseCleanup;
      releaseCleanup = null;
      release();
    }
    host.app.quit();
  }, 4500);
})();