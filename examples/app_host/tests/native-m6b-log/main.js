/* M6b host.log: writes <logs>/<appId>.log with rotation. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }

  async function run() {
    try {
      await host.log.info('hello-info');
      await host.log.warn('hello-warn');
      await host.log.error('hello-error');
      rep('m6b-log-levels-done', {});
    } catch (e) {
      rep('m6b-log-levels-error', { error: (e && e.code) ? e.code : String(e) });
    }

    var big = '';
    for (var k = 0; k < 4000; ++k) big += 'X';
    var batch = [];
    for (var i = 0; i < 70; ++i) {
      batch.push(host.log.info('B' + i + ' ' + big));
    }
    try {
      await Promise.all(batch);
      rep('m6b-log-batch-done', { count: batch.length });
    } catch (e2) {
      rep('m6b-log-batch-error', { error: (e2 && e2.code) ? e2.code : String(e2) });
    }

    var logsPath = '';
    try { logsPath = await host.paths.logs(); } catch (e3) {}
    rep('m6b-log-path', { logs: logsPath });

    setTimeout(function () { host.app.quit(); }, 700);
  }

  run();
})();