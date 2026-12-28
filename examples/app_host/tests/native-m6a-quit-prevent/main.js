/* M6a quit state machine: first before-quit prevents and keeps the app alive;
 * a later quit request waits asynchronously via ctx.wait before allowing exit. */
(function () {
  var count = 0;

  host.lifecycle.on('before-quit', function (ctx) {
    count++;
    try { host.__test.report('m6a-before-quit', { n: count, at: Date.now(), reason: ctx.reason }); } catch (e) {}
    if (count === 1) {
      ctx.preventDefault();
      try { host.__test.report('m6a-prevented', { at: Date.now() }); } catch (e2) {}
      setTimeout(function () { host.app.quit(); }, 450);
    } else {
      ctx.wait(new Promise(function (resolve) {
        setTimeout(function () {
          try { host.__test.report('m6a-wait-done', { at: Date.now() }); } catch (e3) {}
          resolve();
        }, 260);
      }));
    }
  });

  try { host.__test.report('m6a-main-ready', { args: host.app.args }); } catch (e) {}
  setTimeout(function () { host.app.quit(); }, 250);
})();