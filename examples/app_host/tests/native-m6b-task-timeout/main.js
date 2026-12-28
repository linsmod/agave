/* M6b task timeout: handler ignores abort; host warns and continues quit. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }

  var task = host.tasks.run('stuck-task', function () {
    return new Promise(function () {});
  });
  rep('m6b-timeout-started', { id: task.id });

  setTimeout(function () {
    rep('m6b-timeout-quit', {});
    host.app.quit();
  }, 150);
})();