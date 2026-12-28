/* M6b host.tasks: progress coalescing, wait/list/cancel, quit coordination. */
(function () {
  function rep(tag, data) {
    try { host.__test.report(tag, data || {}); } catch (e) {}
  }
  function delay(ms) {
    return new Promise(function (resolve) { setTimeout(resolve, ms); });
  }

  var progressEvents = [];
  host.tasks.on('progress', function (ev) {
    progressEvents.push({ id: ev.id, name: ev.name, progress: ev.progress });
  });

  async function run() {
    var startedAt = Date.now();
    try {
      var quick = host.tasks.run('quick-task', async function (ctx) {
        ctx.progress('a');
        ctx.progress('b');
        await Promise.resolve();
        ctx.progress('c');
        return 42;
      });
      var quickValue = await quick.wait();

      var manual = host.tasks.register('manual-task');
      manual.progress({ step: 1 });
      manual.complete('manual-result');
      var manualValue = await manual.wait();
      var afterQuick = host.tasks.list();
      var quickEvents = progressEvents.filter(function (e) { return e.name === 'quick-task'; });
      var manualEvents = progressEvents.filter(function (e) { return e.name === 'manual-task'; });
      rep('m6b-tasks-basic', {
        quickValue: quickValue,
        manualValue: manualValue,
        quickEvents: quickEvents.map(function (e) { return e.progress; }),
        manualEvents: manualEvents.map(function (e) { return e.progress; }),
        statuses: afterQuick.map(function (t) { return t.name + ':' + t.status; }),
        missingWaitCode: null
      });
    } catch (e) {
      rep('m6b-tasks-basic-error', { error: String(e), stack: e && e.stack });
    }

    try {
      await host.tasks.wait('does-not-exist');
    } catch (e2) {
      rep('m6b-tasks-wait-missing', { code: (e2 && e2.code) ? e2.code : String(e2) });
    }

    var longTask = host.tasks.run('long-task', async function (ctx) {
      ctx.progress(1);
      ctx.progress(2);
      ctx.progress(3);
      await delay(120);
      ctx.progress(4);
      await new Promise(function (resolve) {
        if (ctx.signal.aborted) { resolve(); return; }
        ctx.signal.addEventListener('abort', function () { resolve(); });
      });
      rep('m6b-task-aborted', {
        aborted: ctx.signal.aborted,
        events: progressEvents.filter(function (e) { return e.name === 'long-task'; })
          .map(function (e) { return e.progress; })
      });
      await delay(120);
      rep('m6b-task-cleanup-done', { elapsedMs: Date.now() - startedAt });
      return 'late';
    });
    longTask.wait().then(function (v) {
      rep('m6b-task-wait-resolved', { value: v, status: longTask.status });
    }, function (err) {
      rep('m6b-task-wait-rejected', {
        status: longTask.status,
        code: (err && err.code) ? err.code : String(err)
      });
    });
    rep('m6b-task-started', { id: longTask.id, name: longTask.name });

    setTimeout(function () {
      rep('m6b-task-before-quit', {
        status: longTask.status,
        progressCount: progressEvents.filter(function (e) { return e.name === 'long-task'; }).length
      });
      host.app.quit();
    }, 300);
  }

  run();
})();