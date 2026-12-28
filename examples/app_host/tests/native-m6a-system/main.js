/* M6a WM_QUERYENDSESSION must enter the same before-quit state machine. */
(function () {
  host.lifecycle.on('before-quit', function (ctx) {
    try { host.__test.report('m6a-system-before-quit', { reason: ctx.reason, at: Date.now() }); } catch (e) {}
  });
  try { host.__test.report('m6a-system-ready', {}); } catch (e2) {}
})();