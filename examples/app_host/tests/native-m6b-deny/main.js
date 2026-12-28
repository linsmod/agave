/* M6b capability denials: undeclared tasks/log/native are rejected. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }

  async function run() {
    var r = {};
    try {
      host.tasks.run('x', function () {});
      r.tasks = 'ok';
    } catch (e) {
      r.tasks = (e && e.code) ? e.code : String(e);
    }
    try {
      await host.log.info('x');
      r.log = 'ok';
    } catch (e2) {
      r.log = (e2 && e2.code) ? e2.code : String(e2);
    }
    try {
      await host.native.load('x.node');
      r.native = 'ok';
    } catch (e3) {
      r.native = (e3 && e3.code) ? e3.code : String(e3);
    }
    try {
      await host.__test.rawCall('tasks', 'register', ['t', 'x']);
      r.rawTasks = 'ok';
    } catch (e4) {
      r.rawTasks = (e4 && e4.code) ? e4.code : String(e4);
    }
    try {
      await host.__test.rawCall('log', 'info', ['x']);
      r.rawLog = 'ok';
    } catch (e5) {
      r.rawLog = (e5 && e5.code) ? e5.code : String(e5);
    }
    rep('m6b-deny-result', r);
    host.app.quit();
  }

  run();
})();