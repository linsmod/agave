/* App Realm M5 fixture: provides application-private services, tests provide
 * validation, lazily provides a service, and coordinates child window +
 * lifecycle tests. All contract assertions live in index.html / child.html. */
(function () {
  var recordsApi = null;
  var tempApi = null;
  var lateApi = null;
  var childId = 0;
  var readyCount = 0;
  var childClosed = false;
  var tempDisposed = false;
  var mainReport = {
    realm: host.realm,
    duplicateCode: null,
    invalidMethodCode: null,
    emptyServiceCode: null
  };

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  function hostError(code, message) {
    return new host.HostError(code, message);
  }

  try {
    host.services.provide('records', {});
    mainReport.emptyServiceCode = 'resolved';
  } catch (e) {
    mainReport.emptyServiceCode = codeOf(e);
  }

  recordsApi = host.services.provide('records', {
    events: ['progress', 'tick'],
    query: function (arg) {
      arg = arg || {};
      return {
        rows: [{ id: 1, date: arg.date === undefined ? null : arg.date }],
        echo: arg
      };
    },
    slow: function (arg, ctx) {
      arg = arg || {};
      var ms = typeof arg.ms === 'number' ? arg.ms : 100;
      var tag = arg.tag || 'slow';
      return new Promise(function (resolve, reject) {
        var done = false;
        var timer = setTimeout(function () {
          if (done) return;
          done = true;
          resolve({ ok: true, ms: ms, tag: tag });
        }, ms);
        if (ctx && ctx.signal) {
          ctx.signal.addEventListener('abort', function () {
            if (done) return;
            done = true;
            clearTimeout(timer);
            try {
              host.__test.report('m5-main-abort', { tag: tag, method: 'slow' });
            } catch (e) {}
            reject(hostError('E_CANCELLED', 'handler aborted: ' + tag));
          });
        }
      });
    },
    burst: function () {
      for (var i = 1; i <= 5; ++i)
        recordsApi.emit('progress', { done: i, total: 5 });
      return { burst: true };
    },
    failPlain: function () {
      throw new Error('plain boom');
    },
    failHost: function () {
      throw hostError('E_IO', 'host boom');
    },
    emitBadEvent: function () {
      try {
        recordsApi.emit('bogus', {});
        return 'resolved';
      } catch (e) {
        return codeOf(e);
      }
    }
  });

  try {
    host.services.provide('records', { query: function () { return 1; } });
    mainReport.duplicateCode = 'resolved';
  } catch (e) {
    mainReport.duplicateCode = codeOf(e);
  }
  try {
    host.services.provide('bad', { foo: 1 });
    mainReport.invalidMethodCode = 'resolved';
  } catch (e) {
    mainReport.invalidMethodCode = codeOf(e);
  }

  host.services.provide('restricted', {
    secret: function () { return 'shh'; }
  });

  host.services.provide('control', {
    startChild: function () {
      if (childId)
        return { windowId: childId };
      return host.window.open({
        entry: 'child.html',
        title: 'M5 Child',
        size: [480, 320],
        capabilities: { services: ['records', 'control'] }
      }).then(function (res) {
        childId = res.windowId;
        return { windowId: childId };
      });
    },
    childState: function () {
      return { windowId: childId, ready: readyCount, closed: childClosed };
    },
    ready: function () {
      readyCount++;
      return true;
    },
    emitTick: function (arg) {
      var n = arg && arg.n !== undefined ? arg.n : 0;
      recordsApi.emit('tick', { n: n });
      return true;
    },
    scheduleDispose: function () {
      return new Promise(function (resolve) {
        setTimeout(function () {
          if (tempApi)
            tempApi.dispose();
          tempDisposed = true;
          resolve({ disposed: true });
        }, 80);
      });
    },
    provideLate: function () {
      return new Promise(function (resolve) {
        setTimeout(function () {
          try {
            lateApi = host.services.provide('late', {
              ping: function () { return 'late-pong'; }
            });
            mainReport.lateProvided = true;
          } catch (e) {
            mainReport.lateError = codeOf(e);
          }
          try { host.__test.report('m5-main-late', mainReport); } catch (e2) {}
          resolve({ provided: !!lateApi });
        }, 120);
      });
    },
    isDisposed: function () { return tempDisposed; }
  });

  tempApi = host.services.provide('temp', {
    ping: function () { return 'pong'; },
    slow: function (arg, ctx) {
      arg = arg || {};
      var tag = arg.tag || 'temp';
      var ms = typeof arg.ms === 'number' ? arg.ms : 1200;
      return new Promise(function (resolve, reject) {
        var done = false;
        var timer = setTimeout(function () {
          if (done) return;
          done = true;
          resolve({ tag: tag });
        }, ms);
        if (ctx && ctx.signal) {
          ctx.signal.addEventListener('abort', function () {
            if (done) return;
            done = true;
            clearTimeout(timer);
            try {
              host.__test.report('m5-main-abort', { tag: tag, method: 'temp' });
            } catch (e) {}
            reject(hostError('E_CANCELLED', 'temp handler aborted: ' + tag));
          });
        }
      });
    }
  });

  host.window.on('closed', function (payload) {
    if (payload && payload.windowId === childId)
      childClosed = true;
  });

  try { host.__test.report('m5-main-init', mainReport); } catch (e3) {}
})();