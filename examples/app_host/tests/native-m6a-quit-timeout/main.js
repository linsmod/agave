/* M6a quit timeout: before-quit never settles; host must warn and continue. */
(function () {
  host.lifecycle.on('before-quit', function (ctx) {
    try { host.__test.report('m6a-timeout-before-quit', { reason: ctx.reason }); } catch (e) {}
    return new Promise(function () {});
  });

  try { host.__test.report('m6a-timeout-ready', {}); } catch (e2) {}
  setTimeout(function () {
    try { host.__test.report('m6a-timeout-quit-sent', {}); } catch (e3) {}
    host.app.quit();
  }, 200);
})();