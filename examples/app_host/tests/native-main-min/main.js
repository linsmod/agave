/* App Realm entry for native-main-min: checks the global host and opens a
 * controlled child window via host.window.open. */
(function () {
  var result = {
    host: (typeof host === 'object' && !!host && host.__agaveHost === true),
    realm: (typeof host === 'object' && !!host) ? host.realm : null,
    info: null,
    traversal: null,
    missing: null,
    opened: null
  };

  function codeOf(e) {
    return (e && e.code) ? e.code : String(e);
  }

  host.app.info().then(function (info) {
    result.info = info;
  }, function (e) {
    result.info = { error: codeOf(e) };
  }).then(function () {
    return host.window.open({ entry: '../outside.html' });
  }).then(function () {
    result.traversal = 'resolved';
  }, function (e) {
    result.traversal = codeOf(e);
  }).then(function () {
    return host.window.open({ entry: 'missing.html' });
  }).then(function () {
    result.missing = 'resolved';
  }, function (e) {
    result.missing = codeOf(e);
  }).then(function () {
    return host.window.open({ entry: 'child.html', title: 'Native Child', size: [420, 300] });
  }).then(function (res) {
    result.opened = res;
  }, function (e) {
    result.opened = { error: codeOf(e) };
  }).then(function () {
    return host.__test.report('native-main', result);
  });
})();
