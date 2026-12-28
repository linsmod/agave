/* App Realm M2 fixture: global window events, per-app paths, opening a
 * capability-restricted child and observing its async closing/closed event. */
(function () {
  var R = {
    host: (typeof host === 'object' && !!host && host.__agaveHost === true),
    realm: host.realm,
    currentIsNull: host.window.current === null,
    args: host.app.args,
    info: null,
    paths: null,
    secretsRaw: null,
    opened: null,
    events: []
  };
  var childId = 0;

  function codeOf(e) { return (e && e.code) ? e.code : String(e); }
  var closePayload = null;

  host.window.on('closed', function (payload) {
    R.events.push({ name: 'closed', windowId: payload && payload.windowId });
    if (payload && payload.windowId === childId) {
      closePayload = { at: Date.now(), windowId: payload.windowId };
      host.__test.report('main-child-closed', closePayload);
    }
  });

  host.app.info().then(function (info) {
    R.info = info;
  }).then(function () {
    return host.paths.data();
  }).then(function (p) {
    R.paths = p;
  }, function (e) {
    R.paths = { error: codeOf(e) };
  }).then(function () {
    return host.__test.rawCall('secrets', 'get', ['x']);
  }).then(function () {
    R.secretsRaw = 'resolved';
  }, function (e) {
    R.secretsRaw = codeOf(e);
  }).then(function () {
    return host.window.open({
      entry: 'child.html',
      title: 'M2 Child',
      size: [420, 300],
      capabilities: { window: ['close', 'setTitle', 'state'], paths: ['data'] }
    });
  }).then(function (res) {
    R.opened = res;
    childId = res.windowId;
    return host.__test.report('native-main-m2', R);
  }, function (e) {
    R.opened = { error: codeOf(e) };
    return host.__test.report('native-main-m2', R);
  });
})();