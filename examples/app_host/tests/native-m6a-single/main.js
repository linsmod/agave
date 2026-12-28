/* M6a single-instance: second launch forwards args/cwd to this instance. */
(function () {
  host.lifecycle.on('second-instance', function (payload) {
    payload = payload || {};
    try {
      host.__test.report('m6a-second-instance', {
        args: payload.args || [],
        cwd: payload.cwd || '',
        at: Date.now()
      });
    } catch (e) {}
  });
  try { host.__test.report('m6a-single-ready', { args: host.app.args, singleInstance: host.app.singleInstance }); } catch (e2) {}
})();